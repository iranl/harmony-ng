//! Field semantics in the Android GPUI revision (which predates Apple AutoFill).
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum TextContentType {
    Unspecified,
    Username,
    Password,
}
impl TextContentType {
    pub fn is_secure(self) -> bool {
        self == Self::Password
    }
}

/// Manual entry and discovery use the same local network address policy.
#[cfg(not(feature = "lab"))]
pub(crate) fn hub_address(host: &str) -> bool {
    let host = host.trim_end_matches('.');
    if let Ok(ip) = host.trim_matches(['[', ']']).parse::<std::net::IpAddr>() {
        return match ip {
            std::net::IpAddr::V4(ip) => ip.is_private() || ip.is_link_local(),
            std::net::IpAddr::V6(ip) => ip.is_unique_local() || ip.is_unicast_link_local(),
        };
    }
    host.to_ascii_lowercase().ends_with(".local")
        && host.len() <= 253
        && host.split('.').all(|part| {
            !part.is_empty()
                && part.len() <= 63
                && !part.starts_with('-')
                && !part.ends_with('-')
                && part.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-')
        })
}
