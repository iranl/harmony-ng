# Release tests on hardware

CI runs the firmware against simulated hardware. It cannot see a TV that ignores a code, a radio that
does not pair again, or a Hub that does not come back from an update. This list covers that part. Run it
on a release candidate, before the release goes to everyone.

One person needs about an hour for parts A to H (the times are estimates), with:

- a Hub on Linux 6.18 (Harmony-NG 4) and a touchscreen remote (Elite, 950, Ultimate, Touch);
- one infrared device with a volume, such as a TV or a receiver;
- one Bluetooth host, such as an Android TV, Fire TV or Apple TV;
- an activity that uses both, and a second one that shares the TV;
- a computer that can log in to the Hub over SSH, with the unpacked Hub bundle
  (`harmony-hub-v<version>.tar.gz`) of the **last release**.

Parts I to N are for people who have that hardware. A result with skipped checks is still useful.

## Before you start

- **The order matters.** Nothing before part B changes the Hub. The parts that can cost you the most
  come last.
- **The Hub should already run the version under test.** If it still runs the last release, do parts A
  and B, then H2 to H5, then C to G, and end with H1 and H2.
- **Where the version comes from:** a pre-release is on the **Beta** channel, the build of `main` on
  **Nightly**, which needs sign-in ([DEV_BUILDS.md](DEV_BUILDS.md)).
- **Power:** read the caution in [FIRST_INSTALL_HUB.md](FIRST_INSTALL_HUB.md#the-linux-618-hub-system).
  Never unplug the Hub during part H.
- **If the Hub does not come back**, stop and follow the
  [recovery guide](OFFLINE_UNBRICK_AND_ROOT_GUIDE.md). Send what you have: that is the result that
  matters most.
- "Settings" below is the Settings tab of the web app, `http://<HUB_IP>:8089`.

Write `ok`, `fail` or `skip` for each check. Something that works only on the second try is a `fail`.

## A. Look, change nothing (5 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| A1 | Settings, Hub, Versions | Hub software, web app and remote show the version under test (a remote names only the first three numbers of a nightly) | An update that stopped half way (#824, #917) |
| A2 | Settings, System: write down the free storage and "Running for" | "Running for" matches the last restart you know of | A Hub that restarts by itself (#426); a full flash (#917) |
| A3 | Settings, Remotes: press a key on the remote, then Refresh | The remote has a battery level and was just seen; no slot holds a remote you do not have | RF receiver not started (#410); ghost remotes (#935) |
| A4 | Settings, Bluetooth | The service runs and your hosts are listed | Bluetooth does not start on 6.18 (#602) |
| A5 | Run the crash check below | No `dmesg-ramoops` file, no `Out of memory` line | Crashes that a restart hides (#426, #780) |

The crash check only reads. The Hub keeps the kernel's crash records of its last five resets:

```bash
ssh -i ~/.ssh/harmony_owner_ed25519 root@<HUB_IP> 'ls /data/harmony/crashlogs; dmesg | grep -i "out of memory"'
```

"No such file or directory" is good too: nothing was ever recorded. A `dmesg-ramoops` file from before
this version is not a `fail`; note its name, so that you see a new one later.

## B. Back up (5 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| B1 | Settings, Backup, Full backup, Download | A JSON file that names your devices and activities | No way back for the configuration |
| B2 | In the bundle: `python tools/backup_hub.py <HUB_IP>` | It ends without an error and names a `.tar` file | A computer locked out of SSH (#267, #931) |
| B3 | In the bundle: `python deploy_hub.py <HUB_IP> --dry-run` | It names what it would change and ends with "nothing was changed" | No way back for the firmware |

**Go on only when all three are ok.** Keep these files to yourself: they hold passwords and keys.

## C. Activities and infrared keys (15 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| C1 | Start the first activity on the remote | The devices turn on, the TV takes the right input, the web app shows the same activity | Steps out of order or lost (#582) |
| C2 | Tap Volume Up five times, quickly | Five steps (four if the first tap only opens the volume bar) | Doubled taps, or a volume that runs away (#304, #429) |
| C3 | Hold Volume Up for 3 s, then let go | It climbs without a pause and stops at once | Holds that stop part way (#512) or run on (#429) |
| C4 | Learn a code of a real remote (the device, Add a command, Infrared, Learn), save it and press Test once | The device reacts to one press; the Hub does not restart | A learn that crashes the Hub (#388); codes sent once to a device that needs repeats (#268, #869) |
| C5 | In the remote's button map, give a free key a short, a long and a double press; Push to remote; try all three | Each does its own action, only once | New in 4.0, tested in simulation only (#497) |
| C6 | On the remote, open the TV under Devices and hold an on-screen volume button | The volume climbs and stops when you let go | Holds from the screen (#823) |
| C7 | Switch to the second activity | The shared TV stays on and changes input; what is no longer used turns off | Wrong steps at a switch |
| C8 | Turn the activity off | Every device turns off, and the remote and the web app both show it | Power steps lost |

## D. Bluetooth (10 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| D1 | Forget the Hub on the host and the host on the Hub. Settings, Bluetooth: choose the device, Start pairing, then choose the Hub on the host | Paired and connected within 3 minutes | Pairing that fails with a real host (#602) |
| D2 | In an activity, use the arrows, OK, Back and Home of the remote | One press moves one step; a held arrow scrolls and stops when you let go | Keys seen as long presses, or lost (#381, #462) |
| D3 | Turn everything off, wait for the host to disconnect, then press Connect on it, and Test on one of its commands | It connects and the command arrives | Bluetooth blocked at Power Off (#866) |
| D4 | Save a command with a key code whose name is not that key, bind it to a key of the remote, and press the key | The host gets the same as with Test | Saved commands sent by their name (#680) |

## E. The touchscreen remote (10 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| E1 | Swipe through the pages of an activity, right after its start, and back | One page per swipe, none taken as a tap; the icons are there | Swipes lost or taken as taps (#548, #691); missing icons (#418) |
| E2 | Off the charger, leave the remote alone for 5 minutes, pick it up and press Volume Up | The screen comes back clean and that first press works | Noise or a lost key after a deep standby (#677) |
| E3 | On the remote: Settings, System, RF Pairing & Link, Unpair. Then look at Settings, Remotes in the web app for a minute | The slot is empty, offers Pair, and stays so | A slot that cannot be used again (#448, #783, #935) |
| E4 | Press Pair on that slot and start the pairing on the remote | Paired within about 10 s; the remote leaves the pairing screen at once and shows its activities; Volume Up works | Pairing that hangs or never starts (#432, #937) |

## F. Network and restarts (10 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| F1 | Settings, Network, Wi-Fi: type a network name that does not exist and any 8 characters as password, then press Test | "The Hub stayed on its network", and the app still answers | A Hub lost by a wrong Wi-Fi setting |
| F2 | Settings, Hub, Restart the Hub | It answers again in about a minute; the remote works; the Bluetooth host connects at the next activity | A Hub that needs its plug pulled (#824) |
| F3 | With no update running, unplug the Hub for 10 s | As F2, and no setting is lost | Damage from a power cut |
| F4 | Turn the Wi-Fi of your router off for 2 minutes, then on | The Hub is back within a few minutes, by itself | Wi-Fi that never recovers (#586) |

## G. Restore (5 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| G1 | Download a **new** full backup (D1 and E4 made the first one old). Rename an activity, then restore the new file with "Restore Wi-Fi and Ethernet too" off | "Restored: the Hub stores what the file holds", and the old name is back | A backup that cannot be restored |
| G2 | Start an activity from the remote | Infrared, Bluetooth and the remote's keys still work, with no new pairing | Pairing keys lost in a restore |

## H. Roll back, then update (15 min)

| Id | Do | Must happen | Risk |
|---|---|---|---|
| H1 | In the bundle of the last release: `python deploy_hub.py <HUB_IP>`, and answer `y` when it offers to write its kernel. From a nightly: Channel **Stable**, Check, Install | Versions shows the last release; the devices and activities are there | No way back from a bad release |
| H2 | Settings, Hub, Software update: choose the channel of the version under test, Check, Install | The version is offered, and the **first** try ends with "The Hub runs version ..." without unplugging | Updates that stop half way or do not restart (#824, #917) |
| H3 | Repeat A1, A4 and A5 | As in part A, with no new crash record | Mixed versions after an update (#824) |
| H4 | Settings, Remotes: Update, if the remote is offered one | It ends without an error and the remote restarts with the new version | Radio updates that break off (#85, #88) |
| H5 | Start an activity from the remote, then look at "Running for" in Settings, System | Everything works, and the Hub has not restarted since the update | Trouble that starts minutes after an update (#426) |

An online update never goes from one release to an older one; that is why H1 needs the bundle.

## Optional parts

| Id | Do | Must happen | Risk |
|---|---|---|---|
| **I** | **Companion or Smart Control** | | |
| I1 | Settings, Remotes, Pair on a free slot; hold Menu and Mute on the remote | It shows with its right name | Pairing of screenless remotes |
| I2 | Press each activity key short, then long, with an action on both | Each does its own action | Tested in simulation only (#497) |
| I3 | Companion: bind the two light and the two plug keys to four different commands | Each key sends its own command | Swapped keys (#387, #825, #900) |
| I4 | Hold Volume Up for 5 s | As C3 | Holds that stop part way (#512) |
| **J** | **Hub with 32 MB of memory** (Settings, System, Memory) | | |
| J1 | Do H2, then A5 | The first try works; no `Out of memory` line, no new crash record | An update that runs out of memory (#780) |
| J2 | Leave the Hub on for two hours, then open the web app | It answers, and "Running for" shows no restart | Wi-Fi that stops after a while (#586) |
| **K** | **Harmony Pro 2400** | | |
| K1 | Restart it with only the network cable, no Wi-Fi stored | It is back on Ethernet | A Pro that cannot be reached (#758) |
| K2 | After an hour, read the network log | No change from Ethernet to Wi-Fi | False link drops (#863) |
| K3 | Settings, System, IR outputs: Pulse on each output you use | The emitter flashes on a phone camera | Infrared not enabled (#827) |
| **L** | **Home Assistant** | | |
| L1 | Start an activity from Home Assistant, then another one from the remote | Both sides show the same activity each time | State that drifts apart |
| L2 | Press a remote key bound to a Home Assistant light | The light changes once | Tested in simulation only (#553) |
| L3 | Restart Home Assistant, then repeat L2 | It works again by itself | A connection that does not come back |
| **M** | **Plugins** | | |
| M1 | Install a plugin from the marketplace, pair its device and use it in an activity | It works from the remote | Pairing with real devices (#842) |
| M2 | Look at the plugin after F2 and after H2 | It runs again by itself | Plugins stopped by an update (#805, #824) |
| **N** | **First install, on a Hub with Logitech's firmware** | | |
| N1 | Install with the installer app; name your system (Windows, macOS, Linux) | It makes the stock backup and ends with a working web app | Installs that stop half way (#857, #871, #890) |
| N2 | Look at the devices and activities it brought over, and start one | The same steps, in the same order, as before | Stock setups that change in the move (#582, #724) |

## Send your result

Open a [release test report](https://github.com/Harmony-NG/harmony-ng/issues/new?template=release_test.yml),
one per Hub. Open a separate bug report for a `fail` that has no issue yet, and name its number.
After a week of normal use, add a comment: did the Hub restart by itself, and did anything stop working?

**Never send** backup files, serial numbers, IP, MAC or RF addresses, network names, passwords or tokens.
Logs hold some of these: copy only the lines around the problem, and replace them with `<removed>`.

## For maintainers: before a release

1. **Publish the candidate as a pre-release**, and ask for results with a link to this page.
2. **Wait for two results** from two people, with a week of use each
   ([roadmap, phase 0](ROADMAP.md#phase-0-foundation)). Together they cover a 64 MB Hub, an Elite or
   Ultimate, a screenless remote, an infrared and a Bluetooth device. Say in the release notes what
   nobody tested.
3. **A `fail` in A, B, F, G or H stops the release**: people can lose their Hub or their setup. So
   does any other `fail` that worked in the last release, or that two people see. The rest can go in the
   release notes as known issues.
4. **A fix means a new candidate.** Run the part it touches again, and part H always.
5. **Keep the list short.** Add a check when a bug reached users that CI could not see, and remove one
   when a test in CI covers it. `tests/test_release_checklist.py` keeps the report form in step with
   the ids here.
