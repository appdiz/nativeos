#[path="../src/enroll.rs"]
mod enroll;
#[path="../src/wifi/profile.rs"]
mod profile;

#[test]
fn pc_to_native() {
    let Ok(testdir)=std::env::var("LAB_ENROLL_FIXTURE") else{return;};
    let file=std::path::Path::new(&testdir);
    let mut public=[0u8;128];
    enroll::enroll_public(&[1;32],&[2;16],&[3;32],&mut public);
    assert_eq!(&public[..],std::fs::read(file.join("offer")).unwrap());
    let mut packet:[u8;201]=std::fs::read(file.join("packet")).unwrap().try_into().unwrap();
    let mut record=[0;153];let mut payload=[0;65];
    assert_eq!(enroll::enroll_open(&[9;32],&packet,&mut record,&mut payload),0);
    packet[62]^=1;
    assert_eq!(enroll::enroll_open(&[1;32],&packet,&mut record,&mut payload),0);
    packet[62]^=1;
    assert_eq!(enroll::enroll_open(&[1;32],&packet,&mut record,&mut payload),1);
    let original=record;
    let mut scratch=vec![argon2::Block::default();19*1024];
    let mut password=[0u8;64];
    password[..14].copy_from_slice(b"test master 12");
    for mode in [0,2]{
        record=original;
        payload.fill(0);
        assert_eq!(unsafe{profile::wifi_profile(mode,&password,&mut record,&mut payload,scratch.as_mut_ptr(),&[1;32])},1);
        assert_eq!(&payload[..],std::fs::read(file.join("payload")).unwrap());
    }
}
