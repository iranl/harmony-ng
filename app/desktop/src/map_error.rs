use hng_core::hub::account;
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    Address,
    Login,
    Gateway,
    Account(account::Error),
    Http(u16),
    Invalid,
    Rejected,
    SaveUnconfirmed,
    Network,
    Validation(&'static str),
}

impl Error {
    pub fn message(self) -> String {
        match self {
            Self::Address => "Enter a Hub IP address or host name, optionally with a port.".into(),
            Self::Gateway=>"This address needs a gateway or browser sign-in before the Hub is reachable. Use the Hub’s local address. Companion can’t import browser cookies.".into(),
            Self::Account(e)=>e.message().into(),
            Self::Login => "Sign in with your Hub account.".into(),
            Self::Http(403) => "This action needs a Hub administrator account.".into(),
            Self::Http(409) => {
                "The Hub is busy or the command needs a specific transport. Refresh and try again."
                    .into()
            }
            Self::Http(429) => {
                "The Hub is limiting requests. Wait a minute before trying again.".into()
            }
            Self::Http(300..=399) => {
                "The Hub tried to redirect the connection. Enter its final address directly.".into()
            }
            Self::Http(code) => format!("The Hub returned HTTP {code}."),
            Self::Invalid => {
                "Unexpected response. Check the address and Harmony-NG version.".into()
            }
            Self::Rejected => {
                "The Hub declined that action. Refresh to check its current state.".into()
            }
            Self::SaveUnconfirmed => "The Hub may have saved your changes. Close this draft and check the refreshed list before trying again.".into(),
            Self::Network => {
                "Can’t reach the Hub. Check the network, address and any HTTPS certificate.".into()
            }
            Self::Validation(detail) => detail.into(),
        }
    }
}
pub type Result<T> = std::result::Result<T, Error>;
