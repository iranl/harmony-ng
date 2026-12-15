use crate::activities::{Activity, ActivityList, sorted_activities};
use hng_plugins::api;
use std::{net::Ipv4Addr, time::Duration};

const DEMO: &[u8] = include_bytes!("../../desktop/fixtures/activity-reconnect.json");

#[derive(Debug)]
pub enum ResultPage {
    List(Vec<Activity>),
    Locked,
    Offline,
    Invalid,
}

fn parse(status: u16, bytes: &[u8]) -> ResultPage {
    match api::read::<ActivityList>(status, bytes) {
        Ok(list)
            if serde_json::from_slice::<serde_json::Value>(bytes)
                .is_ok_and(|json| json["activities"].is_array()) =>
        {
            ResultPage::List(sorted_activities(list.activities))
        }
        Err(api::Problem::SignInNeeded) => ResultPage::Locked,
        _ => ResultPage::Invalid,
    }
}

pub fn demo() -> ResultPage {
    parse(200, DEMO)
}

#[cfg(target_os = "android")]
pub fn targets() -> Vec<Ipv4Addr> {
    parse_targets(option_env!("HNG_ANDROID_HUBS").unwrap_or(""))
}

fn parse_targets(value: &str) -> Vec<Ipv4Addr> {
    value
        .split(',')
        .filter_map(|s| s.trim().parse::<Ipv4Addr>().ok())
        .filter(|ip| ip.is_private() || ip.is_loopback())
        .take(2)
        .collect()
}

#[cfg(target_os = "android")]
pub fn load(ip: Ipv4Addr) -> ResultPage {
    load_at(ip, 8089)
}

fn load_at(ip: Ipv4Addr, port: u16) -> ResultPage {
    let call = api::activities();
    if call.method != api::Method::Get || call.path != "/api/activities" {
        return ResultPage::Invalid;
    }
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(5)))
        .max_redirects(0)
        .proxy(None)
        .http_status_as_error(false)
        .build()
        .into();
    let Ok(mut response) = agent.get(format!("http://{ip}:{port}{}", call.path)).call() else {
        return ResultPage::Offline;
    };
    let status = response.status().as_u16();
    if status == 401 {
        return ResultPage::Locked;
    }
    match response
        .body_mut()
        .with_config()
        .limit(1024 * 1024)
        .read_to_vec()
    {
        Ok(bytes) => parse(status, &bytes),
        Err(_) => ResultPage::Invalid,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn fixture_is_the_desktop_activity_list() {
        let ResultPage::List(a) = demo() else {
            panic!()
        };
        assert_eq!(a[0].name, "Watch TV");
        assert_eq!(a[1].name, "Movie night");
    }
    #[test]
    fn order_and_numeric_device_ids() {
        let ResultPage::List(a) = parse(
            200,
            br#"{"activities":[{"id":"b","order":4},{"id":1,"order":2,"deviceIds":[1,"2"]}]}"#,
        ) else {
            panic!()
        };
        assert_eq!(a[0].id, "1");
        assert_eq!(a[0].device_ids, ["1", "2"]);
    }
    #[test]
    fn distinguish_lock_from_bad_response() {
        assert!(matches!(parse(401, b""), ResultPage::Locked));
        assert!(matches!(parse(200, b"{}"), ResultPage::Invalid));
        assert!(matches!(parse(302, b""), ResultPage::Invalid));
    }

    #[test]
    fn network_only_reads_activities() {
        use std::{
            io::{BufRead, BufReader, Write},
            net::TcpListener,
        };
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        let port = listener.local_addr().unwrap().port();
        let worker = std::thread::spawn(move || {
            let (mut socket, _) = listener.accept().unwrap();
            let mut lines = BufReader::new(&socket).lines();
            assert_eq!(
                lines.next().unwrap().unwrap(),
                "GET /api/activities HTTP/1.1"
            );
            for line in lines {
                let header = line.unwrap();
                if header.is_empty() {
                    break;
                }
                assert!(!header.to_ascii_lowercase().starts_with("authorization:"));
            }
            write!(
                socket,
                "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                DEMO.len()
            )
            .unwrap();
            socket.write_all(DEMO).unwrap();
        });
        let response = load_at(Ipv4Addr::LOCALHOST, port);
        worker.join().unwrap();
        assert!(matches!(response,ResultPage::List(list) if list.len()==2));
    }
    #[test]
    fn build_only_accepts_local_targets() {
        assert_eq!(
            parse_targets("example.org,203.0.113.4,192.168.1.2,127.0.0.1,10.0.0.2"),
            [Ipv4Addr::new(192, 168, 1, 2), Ipv4Addr::LOCALHOST]
        );
    }
}
