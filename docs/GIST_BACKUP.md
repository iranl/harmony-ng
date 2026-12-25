# Encrypted backups to GitHub

The Hub can keep copies of its whole configuration in a **secret gist** of your GitHub account:
devices, activities, button maps, settings, accounts, Wi-Fi, MQTT and the Bluetooth pairings, with
their passwords and keys. Every copy is encrypted on the Hub with a passphrase you choose before it
leaves the Hub. GitHub, and anyone who finds the gist, sees only encrypted data, apart from the
gist's description (with your Hub's name) and the file names (the date and time of each copy, and
whether it was automatic or manual).

Set it up in the web app: **Settings**, **Backup**, **Backups to GitHub (encrypted)**.

## What you need

- **A GitHub token** that may write gists, and nothing else:
  - a *classic* token (GitHub, **Settings**, **Developer settings**, **Personal access tokens**,
    **Tokens (classic)**) with only the **gist** scope, or
  - a *fine-grained* token with the account permission **Gists: Read and write**.

  Give it an expiry date you will remember. When it expires the backups stop, and the Backup page
  says so: enter a new token there. Until then the Hub only asks GitHub once a day whether it takes
  the token again.
- **A passphrase** of at least 8 characters. **Keep it somewhere safe outside the Hub** (a password
  manager). Without it nobody can open the backups, not even the Hub after a factory reset, and there
  is no way to get it back.

The Hub keeps the token and the passphrase in a private file. They are not in any download from the
app, and the app never shows them again. A copy of the Hub's whole `/data/harmony` folder (as
`tools/backup_hub.py` makes) does hold them in clear: keep such copies private.

## How many backups are kept

| Kind | When | Kept |
| --- | --- | --- |
| Automatic | every day or every week (you choose), only when the configuration changed | the newest 10; an 11th removes the oldest |
| Manual (**Back up now**, with an optional name) | when you ask | at most 10, never replaced or removed by the Hub; delete one to make room |

The list on the Backup page shows every copy, newest first, with its date and name.

**GitHub keeps every earlier version of a gist**, also of copies that were removed from it (by the
Hub's rotation or by you). They stay encrypted, but they stay. To remove all of them, delete the whole
gist on GitHub (the **Open the gist on GitHub** link); the Hub makes a new one at the next backup.
Deleting the last copy in the list deletes the gist as well: a gist cannot be empty.

## Restore

- **From the list**: **Restore** opens the copy on the Hub and fills in the restore form below it.
  Check what it holds, then **Restore** as with a downloaded file.
- **From a file**: download a copy from the gist on GitHub (**Raw**, then save it), then choose it under
  **Restore** on the Backup page of any Harmony-NG Hub. Enter its passphrase and **Open**.
- On a new or reset Hub, set up the token and passphrase again first, or restore from a file.

When you change the passphrase, the copies already in the gist keep the old one. Restoring one of them
asks for that passphrase.

## Opening a copy without a Hub

A copy is a small JSON file; its `data` is the encrypted backup (docs/API.md 9.3 describes the format:
PBKDF2-HMAC-SHA256 with 200000 rounds, AES-256-GCM). With Python and the `cryptography` package:

```python
import base64, hashlib, json, sys
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

env = json.load(open(sys.argv[1]))
raw = base64.b64decode(env["data"])
rounds, salt, nonce = int.from_bytes(raw[8:12], "big"), raw[12:28], raw[28:40]
key = hashlib.pbkdf2_hmac("sha256", input("Passphrase: ").encode(), salt, rounds, 32)
print(AESGCM(key).decrypt(nonce, raw[40:], raw[:40]).decode())
```

The output is a full backup (`harmony_backup_bundle.json`) that **Restore** takes as it is. It holds
passwords and keys: keep it private.
