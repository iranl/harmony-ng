# Harmony-NG for Vision Pro — room-aware control

Design draft 0.1 · 2026-12-12 · Harmony-NG by iranl and contributors

**Goal.** Walk into the theatre, see the Theatre Hub beside the equipment, look at its badge and pinch to open the right remote. Start a movie with one more pinch. Leave everyday controls beside the couch for use alongside other apps.

**Status.** This document proposes four releases in dependency order. The [current app](README.md) has a SwiftUI window, Bonjour and manual discovery, session sign-in, activities, devices, RF remotes, PS3 BD pairing and HTTP remote taps. It polls for activity changes. The spatial features below still require implementation and headset validation.

## 1. Choose the right surface

| Surface | How the Hub is chosen | What the person can do |
| --- | --- | --- |
| Standard window | Pick a saved or discovered Hub | Manage Hubs, browse activities and devices, open a compact remote |
| Pinned widget | Configure each widget for a specific Hub | Start a favorite activity, control playback or open that Hub's remote |
| Spatial mode | Match saved positions to the current room | Select a floating badge, move it, or open controls near the equipment |
| Recognition experiment | Detect a physical Hub and match it to a saved position | Suggest placement or help restore a misplaced badge |

Keep the window available on visionOS 2 and later. Gate newer features by OS availability, hardware support and authorization. The window must work without spatial permissions.

Use [WidgetKit spatial widgets](https://developer.apple.com/documentation/widgetkit/updating-your-widgets-for-visionos) for persistent controls alongside other apps. Entering **Spatial mode** opens a mixed immersive Full Space. Passthrough remains visible, and visionOS hides other apps while this space is active. Explain that tradeoff before entry and provide an always-reachable **Exit spatial mode** action. [ARKit access rules](https://developer.apple.com/documentation/visionos/setting-up-access-to-arkit-data) preclude continuous room monitoring in the ordinary window or background.

**Selection rule.** Room entry may select a remote. Looking at a target may highlight it. Only an explicit action such as a pinch on Play or a named voice command may send a command. Room changes, reconnection and recognition must never start an activity or change power.

## 2. Foundation — identity, access and fast controls

### Bind to a physical Hub

Extend [AppleHubKit](../apple-shared/Sources/AppleHubKit) to expose the factory `hub_id` from `GET /api/status`. Use Bonjour TXT `id` to locate candidates. See [Hub status, discovery and authentication](../../docs/API.md), sections 1 and 11.

| Local record | Stored fields | Lifetime |
| --- | --- | --- |
| Hub profile | Hub ID, display name, last confirmed origin, optional favorite activity IDs | Until forgotten |
| Room placement | Local placement ID, user-facing room label, Hub ID, world anchor ID, optional default activity ID | Until removed or reset |
| Widget or shortcut | Hub ID and action, with activity or device ID as needed | Until reconfigured or removed |
| Active selection | Hub ID, selection source, session generation, manual override | Current session only |

- Migrate recent addresses after a successful connection. Merge confirmed matches by ID. A missing, empty or `unknown` ID permits manual use only. Keep identical display names distinct.
- Treat network advertisements as hints. A Hub ID alone cannot authenticate an endpoint. Require confirmation before trusting a changed origin or sending credentials there. On an ID mismatch, block the action and offer to reconnect. Never substitute the nearest or last-used Hub.
- Offer **Remember sign-in** per Hub. Exchange the password for a personal access token, close the temporary session and protect the token in Keychain with user presence through Optic ID or device passcode. Keep the existing session-only option. If unlock is canceled, offer manual sign-in.
- Switching Hubs ends the active session. Forgetting a Hub clears its secrets, placements and favorites, invalidates widget and shortcut targets and attempts token revocation. Explain how to revoke manually if offline. Keep room data local and exclude credentials and spatial coordinates from logs.

### Make the remote responsive

Use the authenticated WebSocket snapshot and events for activity progress, device state and remote status. Route taps through `send_command` with `live` enabled. Keep HTTP polling and `/api/ir-send` as fallback when the socket is unavailable before dispatch. Surface rejections. Do not replay a command whose delivery is uncertain. Follow [API sections 5, 10 and 11](../../docs/API.md).

- Bind commands and event handlers to a session generation. On a target change, cancel pending sends and ignore stale replies. Refresh state before re-enabling controls.
- Support hold-to-repeat for volume, channels and navigation. End a hold on release, focus loss, scene deactivation, disconnect or target change. Never repeat power or activity actions.
- Add a compact remote with the Hub name always visible, large separated targets, accessible labels and an expand action. Prioritize transport for movies, playback and volume for music, and source controls for gaming. Preserve access to every device command.
- Add a multi-Hub dashboard with clearly labeled activity, connectivity and last refresh per Hub. Keep one active command target in the window. Let people pin favorites per Hub.
- Expose named activity actions through App Intents for Shortcuts and voice. Resolve ambiguous names explicitly. Require an unlock when the selected Hub needs it.

**Acceptance.** With two same-name fixtures, changing IPs or switching while holding Volume Up cannot send a command to the other Hub. A dropped acknowledgement produces no duplicate. Compare median and 95th-percentile tap-to-dispatch and state-update latency against the current HTTP implementation using the same fixture delays. Verify steady-state activity polling stops while the event stream is healthy.

## 3. Everyday controls — pinned widgets

Start with a **Wall switch** for favorite activities and All Off, and a **Coffee table remote** for play, pause, mute and volume taps. Follow with **Now playing**, **Device controls** and **Favorites**. Each instance has its own configured Hub and a visible room or Hub label.

Use a shared nonsecret configuration store for widget and app targets. Route actions through the same Hub identity and permission checks as the window. When access requires user presence, open the correct Hub in the app for unlock. Never weaken Keychain protection for background execution. Use a timeline for status, indicate stale data and open the compact remote for continuous control.

**Acceptance.** Pin Theatre and Bedroom widgets, switch the app to Bedroom, then use Theatre. Only Theatre receives the request. With Theatre locked, forgotten or offline, show the appropriate recovery action. Confirm placement survives app relaunch on a headset.

## 4. Spatial mode — remember a room and point at a Hub

### First visit

1. Select and verify the Hub in the window. Choose **Remember this room**.
2. Explain Full Space and request world sensing when needed using `NSWorldSensingUsageDescription`. If denied or unsupported, return to the picker with manual control available.
3. Show a movable preview beside the Hub, television or cabinet. Let the person place it somewhere visible even when the Hub is hidden. Ask for a room label and optionally a favorite activity.
4. Add a world anchor through `WorldTrackingProvider`. Save its identifier with the Hub profile only after placement succeeds. Offer **Move**, **Rename** and **Remove** from the badge menu.

### Returning and walking between rooms

Use [RoomTrackingProvider and world anchors](https://developer.apple.com/documentation/visionos/building-local-experiences-with-room-tracking). Test tracked placement positions against the current room's geometry. Discard obsolete room geometry on transition. Persist the placement association across launches and resolve it again when tracking returns. Room labels are user supplied.

| Observation | Expected behavior |
| --- | --- |
| One tracked placement in the current room | After a stable match, select its verified Hub and show its activity |
| Several distinct Hubs in one room | Show labeled badges and require selection |
| Doorway or rapidly changing match | Pause automatic switching and cancel active holds |
| No room, poor lighting, Travel Mode or missing anchor | Show a manual picker and offer to reposition when tracking recovers |
| Manual selection | Keep it until the person chooses **Follow room** or exits spatial mode |
| Matched Hub unavailable | Show its offline or locked state and retain the manual picker |

Start with a one-second stable match before switching automatically. Tune this on hardware. Clear automatic targeting immediately when confidence is lost. Stop tracking on exit and restore the window. Entering a room with a saved favorite merely offers that activity.

### Look and pinch

Render a compact RealityKit badge near the saved position with Hub name, current activity and connection state. Give each badge a generous collision shape, an input target and system hover feedback. A [targeted gesture](https://developer.apple.com/documentation/visionos/adding-3d-content-to-your-app/) opens that Hub's compact remote. Keep power separate from selection. Support direct touch where reachable and expose equivalent controls in the window. No raw gaze data or custom finger tracking is required.

**Acceptance.** Walk between two rooms with identical Hub models, pause at the doorway, then return after relaunch. Verify the displayed target, stable selection and absence of unsolicited commands. Repeat with two Hubs in one room, a closed cabinet, denied permission and a deleted anchor. Confirm spatial mode exits cleanly and window controls still work.

## 5. Experiment — recognize the physical Hub

Try two independent approaches after manual placement works.

- **Unique visual marker.** Associate a different reference image with each Hub during setup. Use image tracking to suggest a badge position when the marker is visible. Keep credentials out of markers.
- **Model recognition.** Train a reference object from a dimensionally accurate Hub model using [Create ML and ARKit object tracking](https://developer.apple.com/documentation/visionos/implementing-object-tracking-in-your-app). Evaluate reflective surfaces, viewing angles, low light, partial occlusion and multiple identical units.

Recognition gives a candidate pose. Use a previously confirmed placement or ask the person to identify the Hub. Require confirmation before moving or rebinding an existing badge. Fall back to manual anchors when the hardware is hidden.

**Release gate.** Record detection rate, time to first detection, false matches and wrong-target commands for each approach. Any wrong-target command blocks release. Keep recognition experimental until hardware trials demonstrate an improvement over manual placement.

## 6. Verification and ownership

- Keep networking, Hub identity and protocol fixtures in AppleHubKit. Keep room matching, selection policy, RealityKit presentation and widget UI in the visionOS project.
- Extend the [host tests](Tests/SessionTests.swift) with synthetic room transitions, duplicate IDs, stale state, interrupted holds, widget routing and authorization failures. Use local fixtures and a controllable clock. Run the [unsigned device and simulator builds](README.md#build-and-test) for each phase.
- Validate spatial placement, relocalization, readability, pinch accuracy, comfort and permissions on Vision Pro before release. Record OS version, room layout, lighting and failures. An SDK build cannot validate those interactions.
