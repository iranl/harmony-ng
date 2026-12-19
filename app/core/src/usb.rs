//! USB HID transport and the stock Hub HID protocol.
//!
//! Port target: `tools/harmony_hid.py` and `tools/usb_state.py`
//! (`docs/APP_TOOLS_DESIGN.md`, sections 3, 4 and 5). Only [`frame`], the
//! reports of the protocol with no device behind them, has landed; the
//! transports and the file requests come with the rest of milestone M1.

pub mod frame;
