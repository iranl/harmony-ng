//! Local-only rehearsal for Setup. The interface has no transport, address or
//! account parameter. Every exchange is checked against synthetic read requests.
use super::*;
use crate::hub_ssh::Output;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Case {
    #[default]
    Good,
    NoTar,
    NoFind,
    NoMetadata,
    NoTools,
    EmptyCache,
    MissingRoot,
    Truncated,
    Interrupted,
    #[cfg(test)]
    EmptyUnproven,
    #[cfg(test)]
    NoExit,
    #[cfg(test)]
    LateSwitch,
    #[cfg(test)]
    Changed,
    #[cfg(test)]
    Stderr,
    #[cfg(test)]
    BadList,
    #[cfg(test)]
    ShortFile,
    #[cfg(test)]
    NestedLink,
}
pub fn unit() -> UnitId {
    UnitId::from_serial("00000000000000-000001").unwrap()
}
pub fn capture(case: Case, dir: &Path, notify: &mut dyn FnMut(Progress)) -> Result<Receipt, Error> {
    export(
        &mut Synthetic {
            case,
            identified: false,
            reads: 0,
        },
        unit(),
        dir,
        notify,
    )
}
struct Synthetic {
    case: Case,
    identified: bool,
    reads: usize,
}
fn reply(s: &[u8]) -> Output {
    Output {
        status: Some(0),
        stdout: s.into(),
        stderr: vec![],
    }
}
fn archive(case: Case) -> Vec<u8> {
    let mut builder = tar::Builder::new(Vec::new());
    for (name, body) in [
        ("cache/", None),
        ("data/", None),
        ("cache/icon", Some("offline")),
        ("data/preferences", Some("demo")),
    ] {
        if name.starts_with("cache")
            && (case == Case::MissingRoot || (body.is_some() && case == Case::EmptyCache))
        {
            continue;
        }
        #[cfg(test)]
        if case == Case::EmptyUnproven && name == "cache/icon" {
            continue;
        }
        let mut header = tar::Header::new_ustar();
        header.set_entry_type(if body.is_some() {
            tar::EntryType::Regular
        } else {
            tar::EntryType::Directory
        });
        let bytes = body.unwrap_or("").as_bytes();
        header.set_size(bytes.len() as u64);
        header.set_mode(0o700);
        header.set_cksum();
        builder.append_data(&mut header, name, bytes).unwrap();
    }
    let mut stream = builder.into_inner().unwrap();
    if case == Case::Truncated {
        stream.truncate(stream.len() - 512);
    }
    stream
}
impl Remote for Synthetic {
    fn host(&self) -> &str {
        "demo.invalid"
    }
    fn exec(&mut self, cmd: &str, input: &[u8], _: Duration) -> Result<Output, SshError> {
        assert!(input.is_empty());
        if cmd.starts_with("part=") {
            #[cfg(test)]
            if self.case == Case::LateSwitch && self.identified {
                return Ok(reply(&[]));
            }
            self.identified = true;
            return Ok(reply(
                b"harmony!\0\0\0\x06unitid\0\0\0\x1500000000000000-000001",
            ));
        }
        assert!(self.identified);
        if cmd == STOCK {
            return Ok(reply(b"2.6.31\n"));
        }
        if cmd == CACHE {
            #[cfg(test)]
            if self.case == Case::EmptyUnproven {
                return Ok(Output {
                    status: Some(1),
                    ..Default::default()
                });
            }
            return Ok(reply(if self.case == Case::EmptyCache {
                b""
            } else {
                b"icon\n"
            }));
        }
        if cmd.contains(" && stat -c ") {
            if self.case == Case::NoMetadata {
                return Ok(Output {
                    status: Some(127),
                    ..Default::default()
                });
            }
            let mut info = "41ed 0 0 0 1 1 1 2 0";
            if cmd.ends_with(" 'cache/icon'") {
                info = "81a4 0 0 7 1 2 1 1 1";
            }
            if cmd.ends_with(" 'data/preferences'") {
                info = "81a4 0 0 4 1 3 2 1 1";
            }
            if cmd.ends_with(" 'data'") {
                info = "41ed 0 0 0 1 1 2 2 0";
            }
            #[cfg(test)]
            if self.case == Case::NestedLink && cmd.ends_with(" 'cache/icon'") {
                info = "a1ff 0 0 7 1 2 1 1 1";
            }
            #[cfg(test)]
            if self.case == Case::Changed && self.reads == 2 && cmd.ends_with(" 'cache/icon'") {
                info = "81a4 0 0 7 2 2 1 1 2";
            }
            return Ok(reply(info.as_bytes()));
        }
        panic!("unexpected backup operation");
    }
    fn exec_to(
        &mut self,
        cmd: &str,
        out: &mut dyn Write,
        _: Duration,
        notify: &mut dyn FnMut(u64),
    ) -> Result<(Option<u32>, Vec<u8>), SshError> {
        assert!(self.identified);
        let mut bytes = vec![];
        if TAR
            .iter()
            .any(|tool| cmd == format!("cd / && {tool} -cf - dev/null"))
        {
            #[cfg(test)]
            if self.case == Case::NoExit {
                return Ok((None, vec![]));
            }
            if matches!(
                self.case,
                Case::NoTar | Case::NoFind | Case::NoTools | Case::NoMetadata
            ) {
                return Ok((Some(127), vec![]));
            }
            #[cfg(test)]
            if matches!(
                self.case,
                Case::BadList | Case::ShortFile | Case::Changed | Case::NestedLink
            ) {
                return Ok((Some(127), vec![]));
            }
            bytes.resize(1536, 0);
        } else if cmd == "cd / && /bin/tar -cf - cache data" {
            bytes = archive(self.case);
            if self.case == Case::Interrupted {
                out.write_all(&bytes[..512]).map_err(SshError::Local)?;
                return Ok((None, vec![]));
            }
            #[cfg(test)]
            if self.case == Case::Stderr {
                out.write_all(&bytes).map_err(SshError::Local)?;
                return Ok((Some(0), b"could not read".to_vec()));
            }
        } else if cmd == local_tar::LIST {
            if matches!(self.case, Case::NoTools | Case::NoFind) {
                return Ok((Some(127), vec![]));
            }
            bytes.extend_from_slice(b"cache\0cache/icon\0data\0data/preferences\0");
            #[cfg(test)]
            if self.case == Case::BadList {
                bytes.extend_from_slice(b"data/../elsewhere\0");
            }
        } else if cmd.contains(" && for f in * .[!.]* ..?*;") {
            if self.case == Case::NoTools {
                return Ok((Some(127), vec![]));
            }
            if cmd.contains(" && cd 'cache' &&") {
                bytes.extend_from_slice(b"icon\0\0");
            } else if cmd.contains(" && cd 'data' &&") {
                bytes.extend_from_slice(b"preferences\0\0");
            } else {
                panic!("unexpected listing");
            }
        } else if cmd.ends_with(" && cat 'cache/icon'") {
            self.reads += 1;
            bytes.extend_from_slice(b"offline");
            #[cfg(test)]
            if self.case == Case::ShortFile {
                bytes.pop();
            }
        } else if cmd.ends_with(" && cat 'data/preferences'") {
            self.reads += 1;
            bytes.extend_from_slice(b"demo");
        } else {
            panic!("unexpected backup operation");
        }
        out.write_all(&bytes).map_err(SshError::Local)?;
        notify(bytes.len() as u64);
        Ok((Some(0), vec![]))
    }
}
