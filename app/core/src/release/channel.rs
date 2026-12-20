//! Update channels, platforms and where their releases are published.

use std::fmt;
use std::str::FromStr;

use serde::Serialize;

use crate::error::Error;

/// The repository's raw files: the release branches are folders of it.
const OFFICIAL: &str = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng";

/// The repository's former raw files location before moving to the Harmony-NG organization.
const FORMER_OFFICIAL: &str = "https://raw.githubusercontent.com/iranl/harmony-ng";

/// The source of the v3 (stock kernel) releases: a mirror setting that names
/// it means the official source (`ota_source_normalize`).
const V3_SOURCE: &str = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota";

/// The GitHub releases, which carry each release's signed staging as the
/// asset `ota-staging-v<version>.tar.gz`.
const RELEASES: &str = "https://github.com/Harmony-NG/harmony-ng/releases/download";

/// The longest branch folder name of a development channel.
const BRANCH_MAX: usize = 64;

/// The builds a Hub follows, as in `payload/source/ota_channel.h`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Channel {
    /// The releases.
    Stable,
    /// The pre-releases too.
    Beta,
    /// The nightly build of `main`.
    Nightly,
    /// The build of a pull request.
    PullRequest(u32),
    /// The build of a branch, by its published folder name (`/` becomes
    /// `-`, `scripts/dev_ota_plan.py`).
    Branch(String),
}

impl Channel {
    /// Whether the development key may sign this channel's builds.
    pub fn is_development(&self) -> bool {
        matches!(self, Self::Nightly | Self::PullRequest(_) | Self::Branch(_))
    }
}

/// The canonical value: `stable`, `beta`, `nightly`, `pr:<N>` or
/// `branch:<name>`, which a development build's manifest names in
/// `dev.channel`.
impl fmt::Display for Channel {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Stable => formatter.write_str("stable"),
            Self::Beta => formatter.write_str("beta"),
            Self::Nightly => formatter.write_str("nightly"),
            Self::PullRequest(number) => write!(formatter, "pr:{number}"),
            Self::Branch(name) => write!(formatter, "branch:{name}"),
        }
    }
}

/// Reads a canonical value. Unlike the Hub, which reads anything else in its
/// channel file as `stable`, an unknown value is an error: here it is the
/// user's argument.
impl FromStr for Channel {
    type Err = Error;

    fn from_str(value: &str) -> Result<Self, Error> {
        let channel = match value {
            "stable" => Some(Self::Stable),
            "beta" => Some(Self::Beta),
            "nightly" => Some(Self::Nightly),
            _ => value
                .strip_prefix("pr:")
                .and_then(pull_request)
                .map(Self::PullRequest)
                .or_else(|| {
                    value
                        .strip_prefix("branch:")
                        .filter(|name| branch_folder_ok(name))
                        .map(|name| Self::Branch(name.to_owned()))
                }),
        };

        channel.ok_or_else(|| Error::InvalidArguments {
            message: format!(
                "unknown update channel {value:?}: stable, beta, nightly, pr:<number> or branch:<name>"
            ),
        })
    }
}

/// A pull request number: 1 to 999999, without leading zeros.
fn pull_request(digits: &str) -> Option<u32> {
    let valid = (1..=6).contains(&digits.len())
        && !digits.starts_with('0')
        && digits.bytes().all(|byte| byte.is_ascii_digit());
    valid.then(|| digits.parse().ok()).flatten()
}

/// A published branch folder name: 1 to 64 of `A-Z a-z 0-9 . _ -`, starting
/// with a letter or a digit, without `..` (`ota_branch_folder_ok`).
fn branch_folder_ok(name: &str) -> bool {
    name.len() <= BRANCH_MAX
        && name.starts_with(|first: char| first.is_ascii_alphanumeric())
        && name
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '_' | '-'))
        && !name.contains("..")
}

/// The system a build's programs run on, the `platform` of its manifest
/// (`payload/source/ota_source.h`). The two C libraries are not compatible:
/// a program of one does not run on the other.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub enum Platform {
    /// Linux 6.18 with uClibc-ng 1.0.24 (32-bit time). A manifest without a
    /// platform is one of these, as on the Hub.
    #[serde(rename = "v4")]
    V4,
    /// Linux 6.18 with uClibc-ng 1.0.59 (64-bit time).
    #[serde(rename = "v4-time64")]
    V4Time64,
}

impl Platform {
    /// The marker as the manifest and `bin/platform` write it.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::V4 => "v4",
            Self::V4Time64 => "v4-time64",
        }
    }
}

impl fmt::Display for Platform {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(self.as_str())
    }
}

impl FromStr for Platform {
    type Err = Error;

    fn from_str(value: &str) -> Result<Self, Error> {
        match value {
            "v4" => Ok(Self::V4),
            "v4-time64" => Ok(Self::V4Time64),
            _ => Err(Error::InvalidArguments {
                message: format!("unknown platform {value:?}: v4 or v4-time64"),
            }),
        }
    }
}

/// Where a release is downloaded from, and what the download must hold:
/// a valid signature shows who built a release, not that it is the one asked
/// for, so a signed release of another platform or version is refused.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Source {
    /// A folder laid out as the release branches are: `manifest.json`,
    /// `manifest.json.sig` and every file at its manifest path; its release
    /// must be built for `platform`.
    Folder { url: String, platform: Platform },
    /// The newest release among folders laid out as [`Source::Folder`]; a
    /// folder without a release (an answer 404) is passed over.
    Newest {
        urls: Vec<String>,
        platform: Platform,
    },
    /// A GitHub release, by version: its signed staging archive, which must
    /// hold that version.
    GithubRelease(String),
}

impl Source {
    /// Where a channel's builds are published, for a platform.
    ///
    /// The beta channel follows the newer release of the beta and stable
    /// branches, as a Hub does (`update.sh` `pick_official_branch`): a full
    /// release goes to the stable branch only. One rule of the Hub's is not
    /// here: it follows the beta branch only while that holds a release of
    /// the Hub's own major version, which needs the device's version; the
    /// deploy compares the majors. A mirror (the update source
    /// setting: `http(s)://` and a host) replaces the official branches of
    /// the stable and beta channels; the development channels always use the
    /// official development branch, as on the Hub.
    pub fn for_channel(
        channel: &Channel,
        platform: Platform,
        mirror: Option<&str>,
    ) -> Result<Self, Error> {
        let branch = |name: &str| format!("{OFFICIAL}/{name}");
        let (stable, beta) = match platform {
            Platform::V4 => (branch("ota4"), branch("ota-beta")),
            Platform::V4Time64 => (branch("ota4-time64"), branch("ota-beta-time64")),
        };
        let folder = |url| Self::Folder { url, platform };
        let official = match channel {
            Channel::Stable => folder(stable.clone()),
            Channel::Beta => Self::Newest {
                urls: vec![beta, stable.clone()],
                platform,
            },
            Channel::Nightly => folder(branch("ota-dev/nightly")),
            Channel::PullRequest(number) => folder(branch(&format!("ota-dev/pr/{number}"))),
            Channel::Branch(name) => folder(branch(&format!("ota-dev/branch/{name}"))),
        };

        let Some(mirror) = mirror else {
            return Ok(official);
        };
        if channel.is_development() {
            return Err(Error::InvalidArguments {
                message: format!(
                    "the {channel} channel comes from the project's development branch only, not from a mirror"
                ),
            });
        }
        // the official stable source, or the v3 one, means the channel's own
        // official source (update.sh, ota_source_normalize)
        let mirror = normalize_mirror(mirror)?;
        if mirror == V3_SOURCE || mirror == stable {
            Ok(official)
        } else {
            Ok(folder(mirror))
        }
    }

    /// A GitHub release, by version (`4.0.0`, with or without a leading `v`).
    pub fn github_release(version: &str) -> Result<Self, Error> {
        let version = version.strip_prefix('v').unwrap_or(version);
        let plain = !version.is_empty()
            && version
                .split('.')
                .all(|field| !field.is_empty() && field.bytes().all(|b| b.is_ascii_digit()));
        if !plain {
            return Err(Error::InvalidArguments {
                message: format!("{version:?} is not a release version, such as 4.0.0"),
            });
        }
        Ok(Self::GithubRelease(version.to_owned()))
    }
}

/// The address, without the user and password a mirror may carry.
impl fmt::Display for Source {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Folder { url, .. } => formatter.write_str(&shown(url)),
            Self::Newest { urls, .. } => {
                let urls: Vec<String> = urls.iter().map(|url| shown(url)).collect();
                write!(formatter, "the newest of {}", urls.join(", "))
            }
            Self::GithubRelease(version) => {
                write!(
                    formatter,
                    "{RELEASES}/v{version}/ota-staging-v{version}.tar.gz"
                )
            }
        }
    }
}

/// `url` as it may be shown, in a message or an output: without the
/// `user:password@`, which a mirror may carry and the download sends as
/// Basic authentication. Everything up to the last `@` is left out, even past
/// the first `/`: a password may hold a `/`, and hiding a path's `@` part
/// costs less than showing a password.
pub(super) fn shown(url: &str) -> String {
    let Some((scheme, rest)) = url.split_once("://") else {
        return url.to_owned();
    };
    match rest.rsplit_once('@') {
        Some((_, after)) => format!("{scheme}://{after}"),
        None => url.to_owned(),
    }
}

/// A mirror as the Hub takes it (`ota_source_url_ok`): `http://` or
/// `https://` and a host, under 256 bytes, URL characters only; then without
/// trailing slashes and the old `/bin/mips` suffix (`ota_source_normalize`).
fn normalize_mirror(mirror: &str) -> Result<String, Error> {
    let host = mirror
        .strip_prefix("https://")
        .or_else(|| mirror.strip_prefix("http://"));
    let valid = mirror.len() < 256
        && host.is_some_and(|host| !host.is_empty() && !host.starts_with('/'))
        && mirror
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || "-_./:@~".contains(c));
    if !valid {
        return Err(Error::InvalidArguments {
            // without the value, which may hold a password
            message: "the update source is not valid: http:// or https:// and a host, \
                      letters, digits and -_./:@~ only, under 256 characters"
                .to_owned(),
        });
    }

    let mirror = mirror.trim_end_matches('/');
    let mirror = mirror.strip_suffix("/bin/mips").unwrap_or(mirror);
    let mirror = mirror.trim_end_matches('/');
    if let Some(rest) = mirror.strip_prefix(FORMER_OFFICIAL) {
        if rest.is_empty() || rest.starts_with('/') {
            return Ok(format!("{OFFICIAL}{rest}"));
        }
    }
    Ok(mirror.to_owned())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn channels_read_and_write_their_canonical_value() {
        for value in ["stable", "beta", "nightly", "pr:317", "branch:feat-x.1_y"] {
            let channel: Channel = value.parse().expect(value);
            assert_eq!(channel.to_string(), value);
        }
        assert_eq!(
            "pr:999999".parse::<Channel>().ok(),
            Some(Channel::PullRequest(999_999))
        );
    }

    #[test]
    fn invalid_channels_are_refused() {
        let long = format!("branch:{}", "a".repeat(65));
        for value in [
            "",
            "Stable",
            " stable",
            "pr:",
            "pr:0",
            "pr:017",
            "pr:1000000",
            "pr:+1",
            "branch:",
            "branch:-x",
            "branch:a..b",
            "branch:a/b",
            &long,
        ] {
            let error = value.parse::<Channel>().expect_err(value);
            assert_eq!(error.exit_code(), 2, "{value}");
        }
    }

    #[test]
    fn only_nightly_pull_request_and_branch_builds_are_development_channels() {
        assert!(!Channel::Stable.is_development());
        assert!(!Channel::Beta.is_development());
        assert!(Channel::Nightly.is_development());
        assert!(Channel::PullRequest(1).is_development());
        assert!(Channel::Branch("x".to_owned()).is_development());
    }

    #[test]
    fn each_channel_and_platform_has_its_official_branch() {
        let folder = |channel: &str, platform| {
            Source::for_channel(&channel.parse().expect(channel), platform, None)
                .expect("official source")
                .to_string()
        };
        let raw = "https://raw.githubusercontent.com/Harmony-NG/harmony-ng";

        assert_eq!(folder("stable", Platform::V4), format!("{raw}/ota4"));
        assert_eq!(
            folder("stable", Platform::V4Time64),
            format!("{raw}/ota4-time64")
        );
        assert_eq!(
            folder("beta", Platform::V4),
            format!("the newest of {raw}/ota-beta, {raw}/ota4")
        );
        assert_eq!(
            folder("beta", Platform::V4Time64),
            format!("the newest of {raw}/ota-beta-time64, {raw}/ota4-time64")
        );
        assert_eq!(
            folder("nightly", Platform::V4),
            format!("{raw}/ota-dev/nightly")
        );
        assert_eq!(
            folder("pr:42", Platform::V4),
            format!("{raw}/ota-dev/pr/42")
        );
        assert_eq!(
            folder("branch:x", Platform::V4),
            format!("{raw}/ota-dev/branch/x")
        );
    }

    #[test]
    fn a_mirror_replaces_the_stable_and_beta_branches_and_is_normalized() {
        let mirror = |channel: &Channel, url| Source::for_channel(channel, Platform::V4, Some(url));

        assert_eq!(
            mirror(&Channel::Stable, "https://mirror.example/ota4/bin/mips/").expect("mirror"),
            Source::Folder {
                url: "https://mirror.example/ota4".to_owned(),
                platform: Platform::V4,
            }
        );
        assert_eq!(
            mirror(&Channel::Beta, "http://10.0.0.2:8080/").expect("mirror"),
            Source::Folder {
                url: "http://10.0.0.2:8080".to_owned(),
                platform: Platform::V4,
            }
        );
    }

    #[test]
    fn the_official_and_v3_sources_as_a_mirror_mean_the_channel_branch() {
        let beta = Source::for_channel(&Channel::Beta, Platform::V4, None).expect("beta");
        for url in [
            "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4/",
            "https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota",
            "https://raw.githubusercontent.com/iranl/harmony-ng/ota4/",
            "https://raw.githubusercontent.com/iranl/harmony-ng/ota",
        ] {
            assert_eq!(
                Source::for_channel(&Channel::Beta, Platform::V4, Some(url)).expect(url),
                beta
            );
        }
    }

    #[test]
    fn invalid_mirrors_and_mirrors_of_development_channels_are_refused() {
        let long = format!("https://{}", "a".repeat(250));
        for url in [
            "ftp://x",
            "https://",
            "https:///x",
            "https://a b",
            "https://x/'",
            &long,
        ] {
            let error =
                Source::for_channel(&Channel::Stable, Platform::V4, Some(url)).expect_err(url);
            assert_eq!(error.exit_code(), 2, "{url}");
        }
        assert!(Source::for_channel(&Channel::Nightly, Platform::V4, Some("https://m")).is_err());

        let refused = Source::for_channel(
            &Channel::Stable,
            Platform::V4,
            Some("http://bob:hunter2!@127.0.0.1/x"),
        )
        .expect_err("a ! in the password");
        assert!(!refused.to_string().contains("hunter2"), "{refused}");
    }

    #[test]
    fn a_mirror_is_shown_without_its_user_and_password() {
        let source = Source::for_channel(
            &Channel::Stable,
            Platform::V4,
            Some("http://bob:hunter2@10.0.0.2:8080/ota4"),
        )
        .expect("mirror");

        assert_eq!(source.to_string(), "http://10.0.0.2:8080/ota4");
        assert_eq!(
            shown("https://a@b@mirror.example/x/manifest.json"),
            "https://mirror.example/x/manifest.json"
        );
        assert_eq!(
            shown("http://bob:hun/ter2@mirror.example/x"),
            "http://mirror.example/x"
        );
        assert_eq!(
            shown("https://mirror.example/x"),
            "https://mirror.example/x"
        );
    }

    #[test]
    fn a_github_release_points_to_its_staging_archive() {
        let source = Source::github_release("v4.0.0").expect("version");

        assert_eq!(
            source.to_string(),
            "https://github.com/Harmony-NG/harmony-ng/releases/download/v4.0.0/ota-staging-v4.0.0.tar.gz"
        );
        for version in ["", "v", "4..0", "4.0.0-beta", "../x"] {
            assert!(Source::github_release(version).is_err(), "{version}");
        }
    }
}
