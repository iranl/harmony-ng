# Harmony-NG Remote for Pebble

## Install

Pair the watch with the [Pebble mobile app](https://repebble.com/app). Keep the phone near the watch. If your phone offers Pebble when opening or sharing **Harmony-NG-1.0.0.pbw**, choose it and follow the install prompt. Keep the .pbw extension.

For a reliable developer installation, use the [Pebble CLI](https://developer.repebble.com/sdk/) and enable **Dev Connection** from the watch's three-dot menu under **Devices** in the phone app. Sign in to the same account on the computer and run these commands from the folder with the PBW.

```sh
pebble login
pebble install --cloudpebble Harmony-NG-1.0.0.pbw
```

For LAN installation with the CLI, use `pebble install --phone PHONE_IP Harmony-NG-1.0.0.pbw`, replacing PHONE_IP with the phone's Wi-Fi address. Keep the phone app open. Disable Dev Connection after testing. A tester with an Appstore link can use **Add To Watch**.

## Set up the hub

1. On first launch, choose **Try demo** to practice with fictional devices. Press Back from Activities to exit the demo.
2. Connect the phone to a trusted Wi-Fi network that can reach your Harmony-NG hub. Check that the hub web UI opens in the phone's browser. This app targets the Harmony-NG 4.x API. Stock Harmony firmware is unsupported.
3. If login is enabled, create a separate **User** personal access token in the hub's **Users & Auth** settings. Use a dedicated token so you can revoke it separately.
4. Open **Harmony-NG** settings in the Pebble mobile app. Enter the hub's private IPv4 address or a name ending in .local, such as `192.168.1.25` or `hub.local:8089`. Enter the token and tap **Connect hub**. Grant local network access when prompted. Reopen the watchapp if needed.
5. Select the activity marked with an asterisk to control it. Choose a different one to start it. Confirm using Down, then Select. Power off works the same way.

## Buttons

Up and Down scroll through lists. Select opens the highlighted item. Back returns or exits. In a control screen, the three rows match the three right-side buttons. A short press sends the large label. Hold for about half a second to send the smaller action. One press sends one command.

| Screen | Up | Select | Down |
| --- | --- | --- | --- |
| Volume | Louder | Mute | Quieter |
| Playback | Next, hold for fast forward | Play/pause, or Play and hold for Pause | Previous, hold for rewind |
| Navigate | Up, hold for left | OK, hold for back | Down, hold for right |
| Shortcuts | Home, hold for guide | Menu, hold for info | Back, hold for exit |

Follow the labels on the watch. Missing commands can leave a dash or move a hold action to a tap. Where supported, holding Play/pause sends Stop. If prompted, choose the target device for this screen. Only devices assigned to the running activity are shown. Refresh from the Activities list after changing the hub configuration.

## Troubleshooting and privacy

- **Phone offline** means the phone bridge did not reply. Check Bluetooth and the Pebble mobile app, then press Select.
- **Check Wi-Fi** or a timeout means the phone could not reach the hub. Verify local network permissions, address and port. Guest Wi-Fi can isolate devices. If a command timed out, check the room before repeating it.
- **Check token** means the hub refused access. Save a fresh User token in the phone settings.
- **No commands** means this activity has no matching named commands for that screen. Check its assigned devices and command names in Harmony-NG. Custom physical remote mappings are not imported.
- One hub is saved at a time. The address and token are in PebbleKit JS local storage on your phone. The token is never included in the watch messages. No analytics or external service is used by the remote. HTTP on port 8089 sends the token unencrypted. Use trusted Wi-Fi only. An HTTPS endpoint defaults to port 443 and needs a certificate the phone trusts.
- A blank token keeps the current one at the same address. Use **Forget hub and token** to clear the settings and revoke the token at the hub when finished. [Phone storage can survive reinstalling](https://developer.repebble.com/guides/communication/using-pebblekit-js/).
