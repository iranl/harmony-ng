# RNDIS Driver Installation & Network Setup Guide

Both the **Logitech Harmony Hub** and the **Harmony touchscreen remotes** (Elite, Ultimate, Touch) communicate with host computers over USB using the **RNDIS** (Remote Network Driver Interface Specification) protocol, presenting themselves as virtual Ethernet-over-USB network cards.

---

## 1. Windows RNDIS Driver Installation (Windows 10 & 11)

Windows 10/11 frequently fails to automatically bind the correct driver, either showing the plugged-in Hub/remote as `Unknown Device` or mistakenly binding it to `usbser.inf` as a `USB Serial Device (COMx)` under **Ports (COM & LPT)**. Additionally, Windows 11 sets `ExcludeFromSelect=*` on its in-box RNDIS driver templates, preventing manual selection in Device Manager.

### Option A: Automated PowerShell Setup (Recommended)

Harmony-NG includes a Microsoft WHQL-signed RNDIS template driver package (`drivers/windows/rndis/`) and an automated, self-elevating setup script.

Run from an elevated or standard PowerShell console (it will prompt for UAC elevation automatically):

```powershell
powershell -ExecutionPolicy Bypass -File tools/setup_remote_driver.ps1
```

The script will automatically:
1. Install the signed RNDIS driver package into the Windows DriverStore via `pnputil` (x86 and x64 Windows; exit status 259, "added but no device needed it", counts as done, and a package that does not install does not stop the steps below).
2. Re-bind `USB\VID_0525&PID_A4A2` (unbinds `usbser.sys` and binds `rndismp.sys`). It also looks for `USB\VID_050D&PID_010D`, `USB\VID_0502&PID_3210` and the remotes' Logitech ids `USB\VID_046D&PID_C12B` / `PID_C132` (only a device bound as a network adapter, a serial port or to no driver; never the remote's HID function). A device the bundled driver does not take gets Windows' own RNDIS driver (step 2b).
3. Locate the new `USB Ethernet/RNDIS Gadget` network adapter.
4. Assign static IP `192.168.2.2/24` (leaving the default gateway empty so internet routing is not affected) when the adapter has no usable `192.168.2.x` address; `.3`, `.4`, ... when another adapter has `.2`.
5. Verify connectivity to `192.168.2.1`.

**Windows on ARM (ARM64, e.g. Snapdragon laptops):** the bundled package cannot be used there: `rndis.inf` declares only `NTx86`, `NTamd64` and `NTia64`, and adding an `NTarm64` section would break the signature in `RNDIS.cat`. Without it, Windows binds the stock remote's gadget (it has no Microsoft OS descriptor) to `usbser.sys` as a COM port. The script detects ARM64 (also from an x64 PowerShell under emulation), skips step 1, and in step 2b binds Windows' own RNDIS driver (`C:\Windows\INF\netrndis.inf`, **Remote NDIS Compatible Device**) to the remote's USB device the way Device Manager's "Let me pick" does: the device's class becomes Net, and the driver is installed although its ids are not in that INF. When that fails, it prints the Device Manager steps of Option B and exits with status 3; `tools/install_remote.py` then stops with the same steps in its hint (`hint.remote_driver_manual`). Steps 3 to 5 are the same on every architecture. A remote on the Linux 6.18 system announces RNDIS through its Microsoft OS descriptor, and Windows binds its own driver by itself.

With `-AdapterGuid <guid>` (the adapter's `InterfaceGuid` from `Get-NetAdapter`) it does only step 4, on that adapter, and only when the adapter has no address but a self-assigned 169.254.x.x one, or no IPv4 address at all (Windows with automatic addressing turned off). `tools/install_remote.py` runs it so when the driver is there and the address is missing (after waiting 10 s for DHCP).

> [!TIP]
> A run of `python remote/setup_remote.py` without `--step` (`python tools/setup_remote.py` in the release bundle) launches this setup tool for you on Windows, right after it rebooted the remote from USB HID mode into USB network mode, when it finds a missing driver, a serial port binding or no `192.168.2.x` address. In every other case run the tool yourself: `--step 1` never starts it, and a run that finds the driver problem already at its start stops and asks you to install the driver.

---

### Option B: Manual Device Manager Driver Selection

This is also what to do on Windows on ARM when the setup script could not bind the driver itself (exit status 3). If your Windows build allows manual selection:
1. Connect the Hub or remote to your PC using a known **data-capable** Micro-USB cable.
2. Press `Win + X` and select **Device Manager**.
3. Locate the device under **Other devices** (or under **Ports (COM & LPT)** if bound as serial).
4. Right-click the device and select **Update driver**.
5. Choose **Browse my computer for drivers** -> **Let me pick from a list of available drivers on my computer**.
6. Select **Network adapters** and click **Next**.
7. In the manufacturer column on the left:
   - Select **Acer Incorporated** (or **Microsoft**).
8. In the model column on the right:
   - Select **USB Ethernet/RNDIS Gadget** (or **Remote NDIS Compatible Device**).
9. Click **Next** and click **Yes** on the Update Driver Warning dialog.

When the list in step 6 has no **Network adapters** (the device is listed under **Ports (COM & LPT)**), use **Have Disk...** in step 7 and open `C:\Windows\INF\netrndis.inf`, then pick **Remote NDIS Compatible Device**. Afterwards run `tools/setup_remote_driver.ps1` (or the install) again: it gives the new adapter its `192.168.2.x` address.

---

### Option C: WSL2 & usbipd-win (Alternative Fallback)

If you prefer to route the USB device directly into a Linux environment via WSL2:

```powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

```bash
ip -br link
sudo ip addr add 192.168.2.2/24 dev <interface>
sudo ip link set <interface> up
```

If you rooted the remote with `setup_remote.py` on Windows, its SSH key is in `%USERPROFILE%\.ssh` on the Windows side. Copy it into WSL first: WSL shows files under `/mnt/c` with open permissions, and ssh refuses a private key that others can read.

```bash
mkdir -p ~/.ssh
cp /mnt/c/Users/<you>/.ssh/harmony_owner_ed25519* ~/.ssh/
chmod 600 ~/.ssh/harmony_owner_ed25519
ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.2.1
```

`usbipd bind` needs an elevated console once. Run the SSH based steps (backup, `deploy_remote.py`) from inside WSL. When the remote reboots it re-enumerates, so run `usbipd attach` again.

---

## 2. Static IP Configuration

The USB Ethernet gadget uses fixed IP subnets on each device:

| Device | Device USB IP | Recommended Host PC IP | Subnet Mask |
| :--- | :--- | :--- | :--- |
| **Harmony Hub** (Stock / Recovery) | `192.168.1.1` | `192.168.1.2` | `255.255.255.0` |
| **Harmony Elite 950 / Ultimate / Touch** | `192.168.2.1` | `192.168.2.2` | `255.255.255.0` |

Do not set a default gateway on the USB adapter: the device is only reachable on its own subnet, and a gateway there can take over the PC's default route.

> [!NOTE]
> Tested on a Harmony Ultimate (2013, skin 100) with the same tooling and network setup as the Elite. Harmony Ultimate Home and Harmony Touch **SHOULD** also work, but are untested, try at your own risk.

### Setting Host Static IP in Windows:
1. Press `Win + R`, type `ncpa.cpl`, and press **Enter** to open Network Connections.
2. Right-click the **RNDIS / USB Ethernet adapter** and choose **Properties**.
3. Double-click **Internet Protocol Version 4 (TCP/IPv4)**.
4. Select **Use the following IP address**:
   - **IP address**: `192.168.2.2` (for the remote) or `192.168.1.2` (for Hub)
   - **Subnet mask**: `255.255.255.0`
   - **Default gateway**: leave empty
5. Leave DNS blank and click **OK**.

### Setting Host Static IP in Linux / WSL2:
```bash
# Identify the USB Ethernet interface (e.g. usb0 or eth1)
ip link show

# Assign static IP to the host interface
sudo ip addr add 192.168.2.2/24 dev usb0
sudo ip link set usb0 up
```

### Setting Host Static IP in macOS:
macOS needs no driver. When the remote is connected over USB, a network service named **RNDIS/Ethernet Gadget** appears. Without a static address, macOS gives it only a self-assigned `169.254.x.x` address, and `192.168.2.1` is unreachable. Assign the address without a router, so your normal internet route is unchanged:
```bash
# Confirm the service name
networksetup -listallnetworkservices

# Assign static IP (remote shown; see the table above for the Hub's subnet)
sudo networksetup -setmanual "RNDIS/Ethernet Gadget" 192.168.2.2 255.255.255.0

# Revert to automatic addressing later
sudo networksetup -setdhcp "RNDIS/Ethernet Gadget"
```

---

## 3. Verifying Connectivity

### Test Ping:
```bash
# Verify connection to the remote:
ping 192.168.2.1

# Verify connection to Harmony Hub:
ping 192.168.1.1
```

### SSH Access:
Both devices run a lightweight Dropbear SSH server:
```bash
# SSH into the remote:
ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.2.1

# SSH into Harmony Hub:
ssh -i ~/.ssh/harmony_owner_ed25519 root@192.168.1.1
```
*(The tools create the private SSH key as `~/.ssh/harmony_owner_ed25519`. `ssh` does not try that name by itself, so pass it with `-i`. For the remote, `python remote/setup_remote.py --ssh-config` adds a `harmony-remote` entry to `~/.ssh/config`; after that `ssh harmony-remote` and plain `ssh root@192.168.2.1` work.)*
