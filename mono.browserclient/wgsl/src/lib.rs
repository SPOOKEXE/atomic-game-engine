//! SPIR-V to WGSL, for a page: WebGPU takes no other shader language.
//!
//! The engine hands over the words it would give Vulkan, already rewritten by
//! `render/src/platform/web/`: combined samplers are split and bindings are numbered the way
//! SDL's WebGPU backend wants them. This only changes the language.
//!
//! The module imports nothing, so a page can run it on whichever thread asks.

use naga::back::wgsl;
use naga::front::spv;
use naga::valid::{Capabilities, ValidationFlags, Validator};

/// Translates one module, or says why not.
pub fn translate(words: &[u8]) -> Result<String, String> {
    let options = spv::Options {
        // SDL's own flip is in the backend; the words describe its coordinate system.
        adjust_coordinate_space: false,
        strict_capabilities: false,
        block_ctx_dump_prefix: None,
        ..Default::default()
    };
    let module = spv::parse_u8_slice(words, &options).map_err(|error| format!("reading: {error}"))?;
    let info = Validator::new(ValidationFlags::all(), Capabilities::all())
        .validate(&module)
        .map_err(|error| format!("checking: {}", chain(&error)))?;
    let text = wgsl::write_string(&module, &info, wgsl::WriterFlags::empty())
        .map_err(|error| format!("writing: {error}"))?;
    // The largest float in its shortest digits is a little above the largest float, and Chrome
    // refuses it.
    Ok(text.replace("340282350000000000000000000000000000000f", "0x1.fffffep+127f"))
}

// An error of naga's names its cause and not the place, which is one level down.
fn chain(error: &dyn std::error::Error) -> String {
    let mut text = error.to_string();
    let mut next = error.source();
    while let Some(cause) = next {
        text.push_str(": ");
        text.push_str(&cause.to_string());
        next = cause.source();
    }
    text
}

/// Room for `size` bytes the caller fills. `wgsl_free` gives it back.
#[no_mangle]
pub extern "C" fn wgsl_alloc(size: usize) -> *mut u8 {
    let mut bytes = Vec::<u8>::with_capacity(size.max(1));
    let pointer = bytes.as_mut_ptr();
    std::mem::forget(bytes);
    pointer
}

/// # Safety
/// `pointer` came from `wgsl_alloc(size)`, or from `wgsl_translate` with its length plus eight.
#[no_mangle]
pub unsafe extern "C" fn wgsl_free(pointer: *mut u8, size: usize) {
    drop(Vec::from_raw_parts(pointer, 0, size.max(1)));
}

/// Translates `size` bytes of SPIR-V. The answer is a block: a word that is 1 for WGSL and 0 for
/// an error, a word with the text's length, and the text.
///
/// # Safety
/// `pointer` holds `size` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn wgsl_translate(pointer: *const u8, size: usize) -> *mut u8 {
    let (good, text) = match translate(std::slice::from_raw_parts(pointer, size)) {
        Ok(text) => (1u32, text),
        Err(text) => (0u32, text),
    };
    let block = wgsl_alloc(text.len() + 8);
    std::ptr::copy_nonoverlapping(good.to_le_bytes().as_ptr(), block, 4);
    std::ptr::copy_nonoverlapping((text.len() as u32).to_le_bytes().as_ptr(), block.add(4), 4);
    std::ptr::copy_nonoverlapping(text.as_ptr(), block.add(8), text.len());
    block
}
