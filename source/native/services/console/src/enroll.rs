use sha2::{Digest,Sha256};
use x25519_dalek::{x25519,X25519_BASEPOINT_BYTES};
use zeroize::{Zeroize,Zeroizing};
use zssh::ed25519_dalek::{Signer,SigningKey};
use base64ct::{Base64,Encoding};
use ccm::{Ccm,aead::{AeadInPlace,KeyInit},consts::{U12,U16}};
type Cipher=Ccm<aes::Aes256,U16,U12>;

fn private(machine:&[u8;32],ticket:&[u8])->Zeroizing<[u8;32]>{
    Zeroizing::new(Sha256::new().chain_update(b"LabEnroll1").chain_update(machine)
        .chain_update(ticket).finalize().into())
}
#[no_mangle]
pub extern "C" fn enroll_public(machine:&[u8;32],ticket:&[u8;16],seed:&[u8;32],out:&mut [u8;128]){
    let pk=x25519(*private(machine,ticket),X25519_BASEPOINT_BYTES);
    let mut msg=[0u8;58];
    msg[..10].copy_from_slice(b"LabEnroll1");
    msg[10..26].copy_from_slice(ticket);
    msg[26..].copy_from_slice(&pk);
    let mut signed=[0u8;96];
    signed[..32].copy_from_slice(&pk);
    signed[32..].copy_from_slice(&SigningKey::from_bytes(seed).sign(&msg).to_bytes());
    let _=Base64::encode(&signed,out);
}
#[no_mangle]
pub extern "C" fn enroll_open(machine:&[u8;32],packet:&[u8;201],record:&mut [u8;153],payload:&mut [u8;65])->i32{
    let sk=private(machine,&packet[..16]);
    let pk=x25519(*sk,X25519_BASEPOINT_BYTES);
    let mut peer=[0u8;32];peer.copy_from_slice(&packet[16..48]);
    let shared=Zeroizing::new(x25519(*sk,peer));
    if *shared==[0;32]{return 0;}
    // ConcatKDFHash, one SHA-256 block, bound to both parties and the ticket.
    let mut key=Sha256::new().chain_update(1u32.to_be_bytes()).chain_update(&*shared)
        .chain_update(b"LabEnroll1").chain_update(&packet[..48]).chain_update(pk).finalize();
    let cipher=Cipher::new_from_slice(&key).unwrap();key.as_mut_slice().zeroize();
    let mut data=Zeroizing::new([0u8;125]);
    data.copy_from_slice(&packet[60..185]);
    if cipher.decrypt_in_place_detached((&packet[48..60]).into(),&packet[..60],
          &mut data[..],(&packet[185..]).into()).is_err(){return 0;}
    // Same WPF1 format as local enrollment. Only the Dell can wrap the key.
    record[..4].copy_from_slice(b"WPF1");
    record[4..32].copy_from_slice(&data[..28]);
    if aes_kw::KekAes256::from(*machine).wrap(&data[28..60],&mut record[32..72]).is_err(){return 0;}
    let local=Cipher::new_from_slice(&data[28..60]).unwrap();
    let (head,body)=record.split_at_mut(72);
    body[..65].copy_from_slice(&data[60..]);
    let Ok(tag)=local.encrypt_in_place_detached((&head[20..32]).into(),head,&mut body[..65]) else{return 0;};
    body[65..].copy_from_slice(&tag);
    payload.copy_from_slice(&data[60..]);
    1
}
