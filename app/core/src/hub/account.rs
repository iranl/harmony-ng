//! Network adapter for existing Hub accounts. All matching is local. In
//! particular, the AutoFill identifier is never used as a network address.
use crate::net::{self, Host, Request};
pub use hng_hub_account::*;
use std::net::IpAddr;
use std::time::Duration;

pub struct LocalHttp;
impl Wire for LocalHttp {
    fn exchange(
        &self,
        address: IpAddr,
        method: &'static str,
        path: &str,
        token: Option<&str>,
        json: Option<&str>,
    ) -> Result<(u16, Vec<u8>), Error> {
        if !local(address) || !path.starts_with("/api/") || path.contains(['\r', '\n']) {
            return Err(Error::Address);
        }
        let host = Host::parse(&address.to_string()).map_err(|_| Error::Address)?;
        let reply = net::request(
            &host,
            PORT,
            &Request {
                method,
                path,
                token,
                json,
            },
            Duration::from_secs(8),
        )
        .map_err(|_| Error::Unreachable)?;
        Ok((reply.status, reply.body))
    }
}

pub fn desktop(app: App) -> Accounts<'static> {
    static STORE: std::sync::LazyLock<SystemVault> = std::sync::LazyLock::new(SystemVault::default);
    Accounts {
        app,
        wire: &LocalHttp,
        vault: &*STORE,
    }
}
