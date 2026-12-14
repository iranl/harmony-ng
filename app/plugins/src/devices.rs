//! "What do you have?": the things a user picks, and the plugins that control each.
//!
//! The plugins come from the Hub's marketplace: its default repository is the official one
//! (iranl/harmony-ng-plugins, [`OFFICIAL_REPOSITORY`]), whose catalog builds each plugin for the
//! Hub's platform. The app pins the Matter bridge and Apple TV downloads.

/// The official plugin repository, the Hub's default (`plugin_mgr.h`).
pub const OFFICIAL_REPOSITORY: &str =
    "https://raw.githubusercontent.com/iranl/harmony-ng-plugins/main/repository.json";

/// Something in the living room.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Thing {
    Ps5,
    Ps4,
    Switch2,
    AppleTv,
    Roku,
    AndroidTv,
    FireTv,
    LgTv,
    SamsungTv,
    SonyTv,
    WakeComputer,
    SmartHome,
}

/// How much a plugin is for a thing.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    /// What most people with it want.
    Recommended,
    /// Adds something (waking it, another way to control it).
    Optional,
    /// Only for some (a jailbroken console): never offered first.
    Advanced,
}

/// A plugin for a thing.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Suggestion {
    pub thing: Thing,
    pub id: &'static str,
    pub role: Role,
}

impl Thing {
    /// In the order the choice shows them.
    pub const ALL: [Thing; 12] = [
        Thing::Ps5,
        Thing::Ps4,
        Thing::Switch2,
        Thing::AppleTv,
        Thing::Roku,
        Thing::AndroidTv,
        Thing::FireTv,
        Thing::LgTv,
        Thing::SamsungTv,
        Thing::SonyTv,
        Thing::WakeComputer,
        Thing::SmartHome,
    ];

    /// The plugins for it, best first. None: the Hub controls it without one (Fire TV).
    pub fn plugins(self) -> &'static [(&'static str, Role)] {
        use Role::*;
        match self {
            Thing::Ps5 => &[
                ("ps5-remote", Recommended),
                ("ps5-wake", Optional),
                ("ps5-ava", Advanced),
            ],
            Thing::Ps4 => &[("ps5-wake", Recommended)],
            Thing::Switch2 => &[("switch2-wake", Recommended)],
            Thing::AppleTv => &[("apple-tv", Recommended)],
            Thing::Roku => &[("roku-ecp", Recommended)],
            Thing::AndroidTv => &[("android-tv", Recommended)],
            Thing::FireTv => &[],
            Thing::LgTv => &[("lg-webos", Recommended)],
            Thing::SamsungTv => &[("samsung-tv", Recommended)],
            Thing::SonyTv => &[("sony-bravia", Recommended), ("android-tv", Optional)],
            Thing::WakeComputer => &[("wol", Recommended)],
            Thing::SmartHome => &[(crate::matter::MATTER_ID, Recommended)],
        }
    }
}

/// The plugins for the things picked, in the order picked, each plugin once (its first thing).
pub fn suggestions(picked: &[Thing]) -> Vec<Suggestion> {
    let mut out: Vec<Suggestion> = Vec::new();
    for &thing in picked {
        for &(id, role) in thing.plugins() {
            if !out.iter().any(|s| s.id == id) {
                out.push(Suggestion { thing, id, role });
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_thing_but_fire_tv_has_a_plugin_and_ava_is_never_first() {
        for thing in Thing::ALL {
            let plugins = thing.plugins();
            assert_eq!(plugins.is_empty(), thing == Thing::FireTv, "{thing:?}");
            if let Some(&(_, role)) = plugins.first() {
                assert_eq!(role, Role::Recommended, "{thing:?}");
            }
        }
        assert!(Thing::Ps5.plugins().contains(&("ps5-ava", Role::Advanced)));
    }

    #[test]
    fn a_plugin_is_suggested_once() {
        let s = suggestions(&[Thing::Ps4, Thing::Ps5, Thing::SonyTv, Thing::AndroidTv]);
        let ids: Vec<&str> = s.iter().map(|s| s.id).collect();
        assert_eq!(
            ids,
            [
                "ps5-wake",
                "ps5-remote",
                "ps5-ava",
                "sony-bravia",
                "android-tv"
            ]
        );
        // ps5-wake came with the PS4, android-tv with the Sony TV
        assert_eq!(s[0].thing, Thing::Ps4);
        assert_eq!(s[4].thing, Thing::SonyTv);
        assert!(suggestions(&[Thing::FireTv]).is_empty());
    }
}
