// One artifact, three consumers. This file is compiled against the generated
// Rust projection; the extern block binds the same libkiller.so as C++/Zig/Lua.
#[path = "gen/amc_generated.rs"]
mod abix;

use abix::*;

fn main() {
    let input: [u8; 10] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
    let input_length = input.len() as u64;

    let crc = unsafe { killer_crc32(input.as_ptr(), input_length) };
    assert_ne!(crc, 0, "crc");

    let mut packed = [0u8; 128];
    let mut packed_length = packed.len() as u64;
    assert_eq!(
        unsafe { killer_compress(input.as_ptr(), input_length, packed.as_mut_ptr(), &mut packed_length) },
        0,
        "compress"
    );
    assert!(packed_length > 0 && packed_length < packed.len() as u64);

    let mut unpacked = [0u8; 128];
    let mut unpacked_length = unpacked.len() as u64;
    assert_eq!(
        unsafe {
            killer_uncompress(
                packed.as_ptr(),
                packed_length,
                unpacked.as_mut_ptr(),
                &mut unpacked_length,
            )
        },
        0,
        "uncompress"
    );
    assert_eq!(unpacked_length, input_length);
    assert_eq!(&unpacked[..input.len()], &input[..]);

    let stats = killer_last_stats();
    assert_eq!(stats.input_bytes, input.len() as u32, "stats input");
    assert_eq!(stats.output_bytes, packed_length as u32, "stats output");
    assert_eq!(stats.checksum, u64::from(crc), "stats checksum");

    println!("killer rust: OK (crc={crc}, {input_length} -> {packed_length} bytes)");
}
