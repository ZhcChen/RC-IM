use redcode_e2ee_core::MlsSession;

#[test]
fn openmls_081_session_states_and_ciphertext_remain_usable() {
    let group = b"dependency-upgrade-room";
    // Generated with the pre-upgrade lockfile; never regenerate with the new dependency set.
    let alice_state = include_bytes!("../interop/fixtures/openmls-0.8.1/alice-state.bin");
    let bob_state = include_bytes!("../interop/fixtures/openmls-0.8.1/bob-state.bin");
    let ciphertext = include_bytes!("../interop/fixtures/openmls-0.8.1/message.bin");
    let mut bob = MlsSession::import(bob_state).expect("import old Bob session");
    let decrypted = bob
        .decrypt(group, ciphertext)
        .expect("decrypt old ciphertext");
    assert_eq!(decrypted.plaintext, b"before dependency upgrade");
    let mut restored = MlsSession::import(&decrypted.state).expect("restore upgraded state");
    assert!(restored.decrypt(group, ciphertext).is_err());
    let (reply, _, _) = restored
        .encrypt(group, b"after dependency upgrade")
        .unwrap();
    let mut alice = MlsSession::import(alice_state).expect("import old Alice session");
    assert_eq!(
        alice.decrypt(group, &reply).unwrap().plaintext,
        b"after dependency upgrade"
    );
}
