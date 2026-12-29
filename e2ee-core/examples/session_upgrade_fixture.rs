use std::{env, fs, path::Path};

use redcode_e2ee_core::MlsSession;

const GROUP: &[u8] = b"dependency-upgrade-room";

fn main() {
    let args: Vec<_> = env::args().collect();
    let directory = Path::new(&args[2]);
    match args[1].as_str() {
        "generate" => {
            let alice = MlsSession::initialize(b"upgrade-alice").unwrap();
            let bob = MlsSession::initialize(b"upgrade-bob").unwrap();
            let mut alice = MlsSession::import(&alice.state).unwrap();
            let mut bob_session = MlsSession::import(&bob.state).unwrap();
            alice.create_group(GROUP).unwrap();
            let added = alice.add_member(GROUP, &bob.key_package).unwrap();
            bob_session.join_group(&added.welcome).unwrap();
            let bob_state = bob_session.export_state().unwrap();
            let (ciphertext, _, alice_state) =
                alice.encrypt(GROUP, b"before dependency upgrade").unwrap();
            fs::create_dir_all(directory).unwrap();
            fs::write(directory.join("alice-state.bin"), alice_state).unwrap();
            fs::write(directory.join("bob-state.bin"), bob_state).unwrap();
            fs::write(directory.join("message.bin"), ciphertext).unwrap();
        }
        "verify-reply" => {
            let mut alice =
                MlsSession::import(&fs::read(directory.join("alice-state.bin")).unwrap()).unwrap();
            let reply = fs::read(&args[3]).unwrap();
            assert_eq!(
                alice.decrypt(GROUP, &reply).unwrap().plaintext,
                b"after dependency upgrade"
            );
        }
        "reply" => {
            let mut bob =
                MlsSession::import(&fs::read(directory.join("bob-state.bin")).unwrap()).unwrap();
            let message = fs::read(directory.join("message.bin")).unwrap();
            assert_eq!(
                bob.decrypt(GROUP, &message).unwrap().plaintext,
                b"before dependency upgrade"
            );
            let (reply, _, _) = bob.encrypt(GROUP, b"after dependency upgrade").unwrap();
            fs::write(&args[3], reply).unwrap();
        }
        other => panic!("unknown command: {other}"),
    }
}
