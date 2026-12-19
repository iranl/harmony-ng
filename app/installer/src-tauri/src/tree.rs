//! The installer's process tree: the script, the tools it runs and their `ssh`, stopped as one.
//!
//! Unix: the script leads a process group of its own, which SIGINT reaches whole; the script passes
//! it on to its running tool, in a session of its own so that its `ssh` never gets it. A kill also
//! ends each process that descends from the script, as the tools are not in its group.
//! Windows: a Job Object that every process the script starts joins, ended with
//! `TerminateJobObject`, and by Windows itself when the app ends (KILL_ON_JOB_CLOSE); `taskkill /T`
//! only when the job could not be made, as it misses a process whose parent has ended.

use std::process::{Child, Command};

/// Makes `command` start a tree [`Tree::new`] can stop: on Unix in its own process group, with
/// SIGINT back to its default, as a parent that ignores it (CI runners, some launchers) would pass
/// that on, and Python then never turns SIGINT into the KeyboardInterrupt that lets it clean up.
pub fn prepare(command: &mut Command) {
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        command.process_group(0);
        // SAFETY: runs in the child between fork and exec; signal(2) is async-signal-safe and
        // touches no memory of the parent.
        unsafe {
            command.pre_exec(|| {
                libc::signal(libc::SIGINT, libc::SIG_DFL);
                Ok(())
            });
        }
    }
    #[cfg(not(unix))]
    let _ = command;
}

/// A started script and everything it starts.
pub struct Tree {
    pid: u32,
    #[cfg(windows)]
    job: Option<job::Job>,
}

impl Tree {
    /// The tree of `child`, started from a command [`prepare`]d. On Windows the script joins its
    /// job right after it starts: Python takes far longer to start than that, so the tools it starts
    /// are in it. Why no job could be made comes back with the tree (it then stops by `taskkill`).
    pub fn new(child: &Child) -> (Self, Option<std::io::Error>) {
        #[cfg(windows)]
        {
            let (job, error) = match job::Job::new().and_then(|job| job.assign(child).map(|()| job))
            {
                Ok(job) => (Some(job), None),
                Err(error) => (None, Some(error)),
            };
            (
                Tree {
                    pid: child.id(),
                    job,
                },
                error,
            )
        }
        #[cfg(not(windows))]
        (Tree { pid: child.id() }, None)
    }

    /// SIGINT to the whole group, which install_hub.py and install_remote.py turn into a clean stop.
    /// Windows has no such signal for a process without a console: there only [`Tree::kill`] stops
    /// a running tool.
    pub fn interrupt(&self) {
        #[cfg(unix)]
        self.signal(libc::SIGINT);
    }

    /// Ends every process of the tree at once.
    pub fn kill(&self) {
        #[cfg(unix)]
        {
            // found before the first kill: a process whose parent has ended is found no more
            let descendants = unix::descendants(self.pid);
            self.signal(libc::SIGKILL);
            for pid in descendants {
                // SAFETY: kill(2) takes no pointers.
                unsafe {
                    libc::kill(pid, libc::SIGKILL);
                }
            }
        }
        #[cfg(windows)]
        match &self.job {
            Some(job) => job.terminate(),
            None => {
                let mut command = Command::new("taskkill");
                command.args(["/PID", &self.pid.to_string(), "/T", "/F"]);
                crate::locate::hide_console(&mut command);
                let _ = command.output();
            }
        }
    }

    #[cfg(unix)]
    fn signal(&self, signal: libc::c_int) {
        let Ok(group) = i32::try_from(self.pid) else {
            return;
        };
        // SAFETY: kill(2) takes no pointers; a negative pid names the child's own process group.
        unsafe {
            libc::kill(-group, signal);
        }
    }
}

#[cfg(unix)]
mod unix {
    use std::collections::HashMap;
    use std::process::{Command, Stdio};

    /// The processes that descend from `root`, by `ps`; none when it cannot run.
    pub fn descendants(root: u32) -> Vec<libc::pid_t> {
        let Ok(output) = Command::new("ps")
            .args(["-A", "-o", "pid=", "-o", "ppid="])
            .stderr(Stdio::null())
            .output()
        else {
            return Vec::new();
        };
        let mut children: HashMap<libc::pid_t, Vec<libc::pid_t>> = HashMap::new();
        for line in String::from_utf8_lossy(&output.stdout).lines() {
            let mut fields = line.split_whitespace().map(str::parse::<libc::pid_t>);
            if let (Some(Ok(pid)), Some(Ok(parent))) = (fields.next(), fields.next()) {
                children.entry(parent).or_default().push(pid);
            }
        }
        let mut found = Vec::new();
        let mut next = libc::pid_t::try_from(root).map_or_else(|_| Vec::new(), |root| vec![root]);
        while let Some(pid) = next.pop() {
            for &child in children.get(&pid).into_iter().flatten() {
                found.push(child);
                next.push(child);
            }
        }
        found
    }
}

#[cfg(windows)]
mod job {
    use std::ffi::c_void;
    use std::io;
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
    use std::process::Child;

    use windows_sys::Win32::System::JobObjects::{
        AssignProcessToJobObject, CreateJobObjectW, JobObjectExtendedLimitInformation,
        SetInformationJobObject, TerminateJobObject, JOBOBJECT_EXTENDED_LIMIT_INFORMATION,
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE,
    };

    /// A Job Object that ends its processes when it is terminated or its last handle closes.
    pub struct Job(OwnedHandle);

    impl Job {
        pub fn new() -> io::Result<Self> {
            // SAFETY: no security attributes and no name; the handle is checked before use.
            let handle = unsafe { CreateJobObjectW(std::ptr::null(), std::ptr::null()) };
            if handle.is_null() {
                return Err(io::Error::last_os_error());
            }
            // SAFETY: a valid handle this function owns alone.
            let job = Job(unsafe { OwnedHandle::from_raw_handle(handle) });
            // SAFETY: a plain C struct, all zero but the flag set below.
            let mut limits: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = unsafe { std::mem::zeroed() };
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            // SAFETY: the pointer and size describe `limits`, which outlives the call.
            let set = unsafe {
                SetInformationJobObject(
                    job.0.as_raw_handle(),
                    JobObjectExtendedLimitInformation,
                    std::ptr::from_ref(&limits).cast::<c_void>(),
                    u32::try_from(std::mem::size_of_val(&limits)).expect("a small struct"),
                )
            };
            if set == 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(job)
        }

        pub fn assign(&self, child: &Child) -> io::Result<()> {
            // SAFETY: both handles are valid for the call: the job's own, the child's from std.
            if unsafe { AssignProcessToJobObject(self.0.as_raw_handle(), child.as_raw_handle()) }
                == 0
            {
                return Err(io::Error::last_os_error());
            }
            Ok(())
        }

        pub fn terminate(&self) {
            // SAFETY: the job's own valid handle.
            unsafe {
                TerminateJobObject(self.0.as_raw_handle(), 1);
            }
        }
    }
}

/// Unix only: on the Windows runner the child of this test never ran (#828), whatever the reason;
/// there the Job Object is checked by the runner's test of a cancelled switch (tests/runner.rs),
/// whose tool and ssh stand-in the kill ends.
#[cfg(all(test, unix))]
mod tests {
    use super::*;
    use std::path::Path;
    use std::time::{Duration, Instant};

    /// A Python that starts BEAT in a session of its own, as install_core.py starts a tool, then
    /// waits for its input to end.
    const PARENT: &str = "import subprocess, sys
subprocess.Popen([sys.executable, sys.argv[1], sys.argv[2]], start_new_session=True)
sys.stdin.read()
";
    /// Beats into the file it is given until it is ended.
    const BEAT: &str = "import sys, time
while True:
    with open(sys.argv[1], 'ab') as beat:
        beat.write(b'.')
    time.sleep(0.05)
";

    fn beats(beat: &Path) -> u64 {
        std::fs::metadata(beat).map_or(0, |file| file.len())
    }

    #[test]
    fn a_kill_ends_the_tools_in_sessions_of_their_own() {
        let folder = tempfile::tempdir().unwrap();
        let (parent, child_script, beat) = (
            folder.path().join("parent.py"),
            folder.path().join("beat.py"),
            folder.path().join("beat"),
        );
        std::fs::write(&parent, PARENT).unwrap();
        std::fs::write(&child_script, BEAT).unwrap();
        let python = if cfg!(windows) { "python" } else { "python3" };
        let mut command = Command::new(python);
        command
            .args([&parent, &child_script, &beat])
            .stdin(std::process::Stdio::piped())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::piped());
        prepare(&mut command);
        let mut child = command.spawn().expect("Python 3 runs");
        let (tree, no_job) = Tree::new(&child);
        assert!(no_job.is_none(), "{no_job:?}");
        let started = Instant::now();
        while beats(&beat) == 0 {
            if started.elapsed() > Duration::from_secs(20) {
                tree.kill();
                let mut stderr = String::new();
                let _ =
                    std::io::Read::read_to_string(&mut child.stderr.take().unwrap(), &mut stderr);
                panic!("the child never beat: {stderr}");
            }
            std::thread::sleep(Duration::from_millis(50));
        }
        tree.kill();
        child.wait().unwrap();
        std::thread::sleep(Duration::from_millis(300));
        let beaten = beats(&beat);
        std::thread::sleep(Duration::from_secs(1));
        assert_eq!(beats(&beat), beaten, "the child still runs");
    }
}
