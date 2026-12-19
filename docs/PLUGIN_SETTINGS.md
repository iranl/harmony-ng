# Plugin settings migrations

This is a proposed manifest contract. The reference implementation works on a private copy of a device inventory. This step alone does not enable settings migrations on a Hub. Keep the existing compatibility checks in place until the Hub can commit or restore both versions together.

## How a plugin requests a settings correction

The release author declares the new settings schema in the manifest. Schema numbers describe saved settings independently of package versions. An existing unversioned settings layout is schema 0. New schemas are integers from 1 to 65535.

The following manifest excerpt fixes a misspelled field and swaps two preset values. A Hub on schema 0 applies both fixes. A Hub on schema 1 only needs the preset swap. A reinstall with schema 2 does neither. Include the normal package identity, entry point, device details and other required capabilities in the complete manifest.

```json
{
  "needs": ["config-migrations-v1"],
  "config_schema": 2,
  "device_definition": {
    "config_fields": [
      { "key": "address", "type": "string" },
      { "key": "mode", "type": "number" }
    ]
  },
  "config_migrations": [
    {
      "from": 0,
      "changes": [
        { "key": "adress", "rename_to": "address" },
        { "key": "mode", "remap": [{ "from": 1, "to": 2 }, { "from": 2, "to": 1 }] }
      ]
    },
    {
      "from": 1,
      "changes": [
        { "key": "mode", "remap": [{ "from": 1, "to": 2 }, { "from": 2, "to": 1 }] }
      ]
    }
  ]
}
```

### Rules and limits

- Include `config-migrations-v1` in `needs` for every release using `config_schema`. Keep existing requirements such as `ipv6`. Use a suitable `min_harmony_version` when a supporting firmware version is assigned. Older Hubs that validate `needs` reject an unsupported capability. Earlier builds may ignore it.
- Supply one direct plan from each supported older schema to the target. An empty `changes` array explicitly means no correction is needed. Up to 8 plans, 16 distinct changes per plan and 32 remap pairs per change are allowed. Skipped releases work without installing intermediate versions if the direct plan exists. A downgrade or missing plan stops the update.
- A schema change on an installed plugin requires a tracked, non-development installation from the same repository. The target ID, version, repository, URL and digest must match the Hub catalog. A local development upload cannot request a migration. A fresh schema-aware install cannot guess the schema of devices left behind by an absent plugin.
- The old and new fields must be declared in `device_definition.config_fields` with the same type. Use strings, signed 32-bit integers or booleans. An unset optional number stored as an empty string stays unset. Keep passwords, pairing material, private files and authentication state outside these rules. The Hub blocks password types, fields marked `sensitive` or `secret` and common credential names including `regist_key`. A name check cannot detect every secret.
- A rule may rename, remap or do both. Each value is matched once against the original value. Missing source fields and unmapped values are left alone. A matching existing destination is retained. A differing destination, overlapping rules or inconsistent mirrored configs cancel the whole update. No delete operation or custom migration script is supported.
- Rules cover only the plugin's own device `config` and `plugins[id]`, including combined IR devices. An `irWhen` reference follows a renamed field only for that plugin's commands. A change that would switch their current IR routing is rejected. The rules cannot reassign buttons, change activities, rewrite other plugins or modify remote profiles.
