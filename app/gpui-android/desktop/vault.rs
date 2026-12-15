//! Called from the shared Setup account worker, never the render loop.
use hng_android_platform::vault::Scope;
use hng_core::hub::account::{App, Error, Profile, Vault, VaultEntry};
use zeroize::Zeroizing;

pub struct AndroidVault;

fn scope(app: App) -> Result<Scope, Error> {
    match app {
        App::Setup => Ok(Scope::Setup),
        // Companion's own account model uses a separate namespace.
        _ => Err(Error::Storage),
    }
}

impl Vault for AndroidVault {
    fn entries(&self, app: App) -> Result<Vec<VaultEntry>, Error> {
        let vault = scope(app)?;
        vault
            .list()
            .map_err(|_| Error::Storage)?
            .into_iter()
            .map(|key| {
                let bytes = vault
                    .read(&key)
                    .map_err(|_| Error::Storage)?
                    .ok_or(Error::Storage)?;
                let entry: VaultEntry =
                    serde_json::from_slice(&bytes).map_err(|_| Error::Storage)?;
                if entry.storage_key()? != key {
                    return Err(Error::Storage);
                }
                Ok(entry)
            })
            .collect()
    }

    fn put(&self, app: App, item: &VaultEntry) -> Result<(), Error> {
        let key = item.storage_key()?;
        let data = Zeroizing::new(serde_json::to_vec(item).map_err(|_| Error::Storage)?);
        scope(app)?.write(&key, &data).map_err(|_| Error::Storage)
    }

    fn delete(&self, app: App, profile: &Profile) -> Result<(), Error> {
        scope(app)?
            .delete(&profile.storage_key()?)
            .map_err(|_| Error::Storage)
    }
}
