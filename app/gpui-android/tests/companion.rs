//! The mobile clients share this code. Exercise its fixtures without linking
//! GPUI, Bonjour, or an Apple framework on Windows and Linux.
#![cfg(not(target_os = "android"))]
#![allow(dead_code, unused_imports)]

#[path = "../../gpui-ios/src/discovery.rs"]
mod discovery;
#[path = "../../gpui-ios/src/hub.rs"]
mod hub;
#[path = "../../gpui-ios/src/keypad.rs"]
mod keypad;
#[path = "../../gpui-ios/src/live.rs"]
mod live;
#[path = "../../gpui-ios/src/plugins.rs"]
mod plugins;
#[path = "../../gpui-ios/src/profiles.rs"]
mod profiles;
#[path = "../../gpui-ios/src/sender.rs"]
mod sender;
#[path = "../../gpui-ios/src/setup.rs"]
mod setup;
#[path = "../../gpui-ios/src/store.rs"]
mod store;
#[path = "../../gpui-ios/src/typing.rs"]
mod typing;
