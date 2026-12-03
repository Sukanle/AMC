// No zlib.h here. The generated projection is the only description of the
// foreign ABI this file has: it carries the declarations, the layout
// assertions and the expected symbol list.
#[path = "gen/rust/amc_generated.rs"]
mod abix;

use abix::*;
use core::ffi::{c_uint, c_ulonglong};

fn main() {
    let input: [u8; 10] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
    unsafe {
        let bound = compressBound(input.len() as c_ulonglong);
        let mut packed = vec![0u8; bound as usize];
        let mut packed_length = bound;
        let status = compress2(
            packed.as_mut_ptr(),
            &mut packed_length,
            input.as_ptr(),
            input.len() as c_ulonglong,
            9,
        );
        assert_eq!(status, 0, "compress2");

        let mut unpacked = vec![0u8; input.len()];
        let mut unpacked_length = input.len() as c_ulonglong;
        let status = uncompress(
            unpacked.as_mut_ptr(),
            &mut unpacked_length,
            packed.as_ptr(),
            packed_length,
        );
        assert_eq!(status, 0, "uncompress");
        assert_eq!(&unpacked[..], &input[..], "round-trip");

        let crc = crc32(0, input.as_ptr(), input.len() as c_uint);
        assert_ne!(crc, 0, "crc");

        println!(
            "brownfield rust: OK (crc={crc}, {} -> {} bytes)",
            input.len(),
            packed_length
        );
    }
}
