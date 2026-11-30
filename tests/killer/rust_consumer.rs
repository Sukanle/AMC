// One artifact, three consumers. This file is compiled against the generated
// Rust projection; the extern block binds the same libkiller.so as C++/Zig/Lua.
#[path = "gen/amc_generated.rs"]
mod abix;

use abix::*;

fn main() {
    let input: [u8; 10] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];

    // The ABIX-STD span parameter becomes a plain `&[u8]` in the safe facade.
    // No pointer, length or unsafe block is written by the consumer.
    let crc = safe::killer_crc32(&input);
    assert_ne!(crc, 0, "crc");
    assert_eq!(safe::killer_verify(&input), 0, "verify");

    let stats = safe::killer_last_stats();
    assert_eq!(stats.input_bytes, input.len() as u32, "stats input");
    assert!(stats.output_bytes > 0, "stats output");
    assert_eq!(stats.checksum, u64::from(crc), "stats checksum");

    println!(
        "killer rust: OK (crc={crc}, {} bytes verified, no unsafe blocks)",
        input.len()
    );
}
