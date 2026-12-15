//! The OS owns all encryption keys. The filesystem contains only ciphertext
//! under opaque names, never a Hub password, plaintext token, or key material.
use super::{JByteArray, Reply, Unavailable, with_host};
use sha2::{Digest, Sha256};
use zeroize::Zeroizing;

#[derive(Clone, Copy)]
pub enum Scope {
    Setup,
    Companion,
    Owner,
}

impl Scope {
    fn call(self, operation: &str, id: &str, data: &[u8]) -> Result<Option<Reply>, Unavailable> {
        with_host(|env, host| {
            let name = env.new_string(match self {
                Self::Setup => "setup",
                Self::Companion => "companion",
                Self::Owner => "owner",
            })?;
            let op = env.new_string(operation)?;
            let key = env.new_string(id)?;
            let input = env.byte_array_from_slice(data)?;
            let value = env
                .call_method(
                    host,
                    "vault",
                    "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;[B)[B",
                    &[(&name).into(), (&op).into(), (&key).into(), (&input).into()],
                )?
                .l()?;
            if value.is_null() {
                return Ok(None);
            }
            let value = JByteArray::from(value);
            Ok(Some(Zeroizing::new(env.convert_byte_array(&value)?)))
        })
    }

    pub fn opaque_id(account: &str) -> String {
        format!("{:x}", Sha256::digest(account.as_bytes()))
    }
    pub fn read(self, key: &str) -> Result<Option<Reply>, Unavailable> {
        self.call("read", key, &[])
    }
    pub fn write(self, key: &str, data: &[u8]) -> Result<(), Unavailable> {
        self.call("write", key, data)?.ok_or(Unavailable)?;
        if self.read(key)?.as_deref().map(Vec::as_slice) == Some(data) {
            Ok(())
        } else {
            Err(Unavailable)
        }
    }
    pub fn delete(self, key: &str) -> Result<(), Unavailable> {
        self.call("delete", key, &[])?.ok_or(Unavailable)?;
        if self.read(key)?.is_none() {
            Ok(())
        } else {
            Err(Unavailable)
        }
    }
    pub fn list(self) -> Result<Vec<String>, Unavailable> {
        let bytes = self.call("list", "", &[])?.ok_or(Unavailable)?;
        let names = std::str::from_utf8(&bytes).map_err(|_| Unavailable)?;
        Ok(names.lines().map(String::from).collect())
    }
}
