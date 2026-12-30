use argon2::{Argon2, Block};
use ccm::{
    aead::{AeadInPlace, KeyInit},
    consts::{U12, U16},
    Ccm,
};
use zeroize::Zeroize;

type Cipher = Ccm<aes::Aes256, U16, U12>;
// Version 1: magic, 16-byte salt, 12-byte nonce, TPM-wrapped key, encrypted SSID + PMK, tag.
const MAGIC: &[u8; 4] = b"WPF1";
const BLOCKS: usize = 19 * 1024;

/// Modes: 0 master unlock, 1 create, 2 TPM unlock. machine is null without a TPM.
/// scratch is a private page-aligned 19 MiB allocation supplied by Native.
/// On seal, record[4..32] must contain fresh RDSEED bytes.
#[no_mangle]
pub unsafe extern "C" fn wifi_profile(
    seal: i32,
    password: &[u8; 64],
    record: &mut [u8; 153],
    payload: &mut [u8; 65],
    scratch: *mut Block,
    machine: *const [u8; 32],
) -> i32 {
    if seal != 1 {
        payload.zeroize();
    }
    if seal == 1 {
        record[..4].copy_from_slice(MAGIC);
        record[32..72].fill(0);
    } else if &record[..4] != MAGIC {
        return 0;
    }
    let mut key = [0u8; 32];
    if seal == 2 {
        let Some(kek) = machine.as_ref() else {
            return 0;
        };
        if aes_kw::KekAes256::from(*kek)
            .unwrap(&record[32..72], &mut key)
            .is_err()
        {
            key.zeroize();
            return 0;
        }
    } else {
        let pass = password.split(|&b| b == 0).next().unwrap();
        if !(12..=63).contains(&pass.len()) || scratch.is_null() {
            return 0;
        }
        core::ptr::write_bytes(scratch, 0, BLOCKS);
        let memory = core::slice::from_raw_parts_mut(scratch, BLOCKS);
        let result = Argon2::default().hash_password_into_with_memory(
            pass,
            &record[4..20],
            &mut key,
            &mut *memory,
        );
        for block in memory {
            block.zeroize();
        }
        if result.is_err() {
            key.zeroize();
            return 0;
        }
        if seal == 1 {
            if let Some(kek) = machine.as_ref() {
                if aes_kw::KekAes256::from(*kek)
                    .wrap(&key, &mut record[32..72])
                    .is_err()
                {
                    key.zeroize();
                    return 0;
                }
            }
        }
    }
    let cipher = Cipher::new((&key).into());
    key.zeroize();
    let (header, body) = record.split_at_mut(72);
    let nonce = (&header[20..32]).into();
    let (data, tag) = body.split_at_mut(65);
    if seal == 1 {
        data.copy_from_slice(payload);
        match cipher.encrypt_in_place_detached(nonce, header, data) {
            Ok(t) => tag.copy_from_slice(&t),
            Err(_) => {
                data.zeroize();
                return 0;
            }
        }
    } else {
        if cipher
            .decrypt_in_place_detached(nonce, header, data, (&*tag).into())
            .is_err()
        {
            data.zeroize();
            return 0;
        }
        payload.copy_from_slice(data);
        data.zeroize();
    }
    1
}

#[cfg(test)]
#[test]
fn profile_roundtrip() {
    let mut scratch = vec![Block::default(); BLOCKS];
    let mut record = [7; 153];
    let mut payload = [9; 65];
    let mut password = [0; 64];
    password[..12].fill(65);
    let mut run = |seal, pass: &[u8; 64], r: &mut [u8; 153], p: &mut [u8; 65]| unsafe {
        wifi_profile(seal, pass, r, p, scratch.as_mut_ptr(), &[42; 32])
    };
    assert_eq!(run(1, &password, &mut record, &mut payload), 1);
    assert_ne!(&record[72..137], &payload);
    let mut copy = record;
    assert_eq!(run(0, &password, &mut copy, &mut payload), 1);
    assert_eq!(payload, [9; 65]);
    copy = record;
    assert_eq!(run(2, &[0; 64], &mut copy, &mut payload), 1);
    assert_eq!(payload, [9; 65]);
    copy = record;
    assert_eq!(
        unsafe {
            wifi_profile(
                2,
                &[0; 64],
                &mut copy,
                &mut payload,
                core::ptr::null_mut(),
                &[43; 32],
            )
        },
        0
    );
    assert_eq!(payload, [0; 65]);
    copy = record;
    copy[40] ^= 1;
    assert_eq!(run(0, &password, &mut copy, &mut payload), 0);
    assert_eq!(payload, [0; 65]);
    password[0] = 66;
    assert_eq!(run(0, &password, &mut record, &mut payload), 0);
    assert_eq!(payload, [0; 65]);
}
