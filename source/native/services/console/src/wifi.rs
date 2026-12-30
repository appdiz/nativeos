//! WPA2-Personal, SHA1 key descriptor version 2 and CCMP-128.
//! The C driver owns the association, replay counters and session keys.
use ccm::{aead::{AeadInPlace,KeyInit},consts::{U8,U13},Ccm};
use hmac::{Hmac,Mac};
use sha1::Sha1;
use zeroize::Zeroize;
#[path = "wifi/profile.rs"]
mod profile;
type Ccmp = Ccm<aes::Aes128,U8,U13>;
type H = Hmac<Sha1>;

extern "C" {
    fn lab_wifi_join(ssid:*const u8,n:usize,pmk:*const u8)->i32;
}

pub fn join(b:&[u8;65])->bool {
    let n=b[0] as usize;
    (1..=32).contains(&n) && unsafe{lab_wifi_join(b[1..].as_ptr(),n,b[33..].as_ptr())!=0}
}

// The desktop supplies fixed-size, non-overlapping SSID and password buffers.
#[no_mangle]
pub extern "C" fn wifi_pmk(ssid: &[u8; 33], pass: &[u8; 64], out: &mut [u8; 32]) -> i32 {
    out.zeroize();
    let name = ssid.split(|&c| c == 0).next().unwrap();
    let password = pass.split(|&c| c == 0).next().unwrap();
    if !(1..=32).contains(&name.len()) || !(8..=63).contains(&password.len())
        || !password.iter().all(|c| (32..=126).contains(c)) {
        return 0;
    }
    pbkdf2::pbkdf2_hmac::<Sha1>(password, name, 4096, out);
    1
}

#[test]
fn desktop_wpa2_key() {
    let mut ssid = [0; 33];
    let mut pass = [0; 64];
    let mut out = [0; 32];
    ssid[..4].copy_from_slice(b"IEEE");
    pass[..8].copy_from_slice(b"password");
    assert_eq!(wifi_pmk(&ssid, &pass, &mut out), 1);
    assert_eq!(out, [0xf4,0x2c,0x6f,0xc5,0x2d,0xf0,0xeb,0xef,0x9e,0xbb,0x4b,0x90,0xb3,0x8a,0x5f,0x90,
                     0x2e,0x83,0xfe,0x1b,0x13,0x5a,0x70,0xe2,0x3a,0xed,0x76,0x2e,0x97,0x10,0xa1,0x2e]);
    pass[7] = 0;
    assert_eq!(wifi_pmk(&ssid, &pass, &mut out), 0);
    assert_eq!(out, [0; 32]);
}

#[no_mangle]
pub extern "C" fn wifi_ptk(pmk:&[u8;32],client:&[u8;6],ap:&[u8;6],
    snonce:&[u8;32],anonce:&[u8;32],out:&mut [u8;48]) {
    let mut state=<H as Mac>::new_from_slice(pmk).unwrap();
    state.update(b"Pairwise key expansion\0");
    state.update(client.min(ap));
    state.update(client.max(ap));
    state.update(snonce.min(anonce));
    state.update(snonce.max(anonce));
    for (i,dst) in out.chunks_mut(20).enumerate(){
        let mut h=state.clone();
        h.update(&[i as u8]);
        let mut block=h.finalize().into_bytes();
        dst.copy_from_slice(&block[..dst.len()]);
        block.zeroize();
    }
}

#[no_mangle]
pub unsafe extern "C" fn wifi_mic(kck:&[u8;16],data:*mut u8,n:usize,verify:i32)->i32 {
    if !(99..=1536).contains(&n){return 0;}
    let frame=core::slice::from_raw_parts_mut(data,n);
    let mut h=<H as Mac>::new_from_slice(kck).unwrap();
    h.update(&frame[..81]);
    h.update(&[0;16]);
    h.update(&frame[97..]);
    if verify!=0{return h.verify_truncated_left(&frame[81..97]).is_ok() as i32;}
    frame[81..97].copy_from_slice(&h.finalize().into_bytes()[..16]);
    1
}

#[no_mangle]
pub unsafe extern "C" fn wifi_unwrap(kek:&[u8;16],src:*const u8,n:usize,dst:*mut u8)->i32 {
    if !(24..=512).contains(&n)||n%8!=0{return 0;}
    let kw=aes_kw::KekAes128::from(*kek);
    kw.unwrap(core::slice::from_raw_parts(src,n),core::slice::from_raw_parts_mut(dst,n-8)).is_ok() as i32
}

#[no_mangle]
pub unsafe extern "C" fn wifi_ccmp(tk:&[u8;16],nonce:&[u8;13],aad:*const u8,alen:usize,
    data:*mut u8,n:usize,rx:i32)->i32 {
    if !matches!(alen,22|24)||n>1512{return 0;}
    let cipher=Ccmp::new(tk.into());
    let a=core::slice::from_raw_parts(aad,alen);
    let (payload,tag)=core::slice::from_raw_parts_mut(data,n+8).split_at_mut(n);
    if rx!=0{
        return cipher.decrypt_in_place_detached(nonce.into(),a,payload,(&*tag).into()).is_ok() as i32;
    }
    match cipher.encrypt_in_place_detached(nonce.into(),a,payload) {
        Ok(t)=>{tag.copy_from_slice(&t);1}
        Err(_)=>0
    }
}
