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
use std::collections::{BTreeSet, HashMap};

/// Translates one module, or says why not.
pub fn translate(words: &[u8]) -> Result<String, String> {
    let options = spv::Options {
        // SDL's own flip is in the backend; the words describe its coordinate system.
        adjust_coordinate_space: false,
        strict_capabilities: false,
        block_ctx_dump_prefix: None,
        ..Default::default()
    };
    let mut module = spv::parse_u8_slice(words, &options).map_err(|error| format!("reading: {error}"))?;
    count_layers(&mut module);
    let info = Validator::new(ValidationFlags::all(), Capabilities::all())
        .validate(&module)
        .map_err(|error| format!("checking: {}", chain(&error)))?;
    let text = wgsl::write_string(&module, &info, wgsl::WriterFlags::empty())
        .map_err(|error| format!("writing: {error}"))?;
    // The largest float in its shortest digits is a little above the largest float, and Chrome
    // refuses it.
    let text = text.replace("340282350000000000000000000000000000000f", "0x1.fffffep+127f");
    Ok(meetings(&module) + &text)
}

/// Turns the count of samples of an image that has layers and no samples into the count of its
/// layers. SPIR-V has no word for that count alone, so the engine writes the other one.
fn count_layers(module: &mut naga::Module) {
    let (types, globals) = (&module.types, &module.global_variables);
    let entries = module.entry_points.iter_mut().map(|entry| &mut entry.function);
    for function in module.functions.iter_mut().map(|(_, function)| function).chain(entries) {
        let layered: Vec<_> = function
            .expressions
            .iter()
            .filter(|(_, expression)| {
                let naga::Expression::ImageQuery { image, query: naga::ImageQuery::NumSamples } = expression else {
                    return false;
                };
                let of = match function.expressions[*image] {
                    naga::Expression::GlobalVariable(global) => globals[global].ty,
                    naga::Expression::FunctionArgument(index) => function.arguments[index as usize].ty,
                    _ => return false,
                };
                matches!(types[of].inner, naga::TypeInner::Image { arrayed: true, class, .. } if !class.is_multisampled())
            })
            .map(|(handle, _)| handle)
            .collect();
        for handle in layered {
            if let naga::Expression::ImageQuery { query, .. } = &mut function.expressions[handle] {
                *query = naga::ImageQuery::NumLayers;
            }
        }
    }
}

type Bindings = BTreeSet<(u32, u32)>;

/// One line, `// meets GROUP TEXTURE SAMPLER`, for each texture and sampler of different slots that
/// a browser takes to be used together. A function called with two pairs is read as using either
/// texture with either sampler, so a filtering sampler of one is refused for the texture of the
/// other. SDL's backend reads these lines when it chooses which samplers may filter.
fn meetings(module: &naga::Module) -> String {
    // What each function's parameters can be. A function comes after those it calls, so going
    // backwards every caller has been read before the function is.
    let mut given: HashMap<(naga::Handle<naga::Function>, u32), Bindings> = HashMap::new();
    let mut met = BTreeSet::new();
    for entry in &module.entry_points {
        read(module, None, &entry.function, &mut given, &mut met);
    }
    for (handle, function) in module.functions.iter().rev() {
        read(module, Some(handle), function, &mut given, &mut met);
    }
    met.iter()
        .filter(|(texture, sampler)| texture.0 == sampler.0 && texture.1 + 1 != sampler.1)
        .map(|(texture, sampler)| format!("// meets {} {} {}\n", texture.0, texture.1, sampler.1))
        .collect()
}

fn read(
    module: &naga::Module,
    handle: Option<naga::Handle<naga::Function>>,
    function: &naga::Function,
    given: &mut HashMap<(naga::Handle<naga::Function>, u32), Bindings>,
    met: &mut BTreeSet<((u32, u32), (u32, u32))>,
) {
    let bound = |expression: naga::Handle<naga::Expression>,
                 given: &HashMap<(naga::Handle<naga::Function>, u32), Bindings>| {
        match function.expressions[expression] {
            naga::Expression::GlobalVariable(global) => module.global_variables[global]
                .binding
                .iter()
                .map(|at| (at.group, at.binding))
                .collect(),
            naga::Expression::FunctionArgument(index) => handle
                .and_then(|this| given.get(&(this, index)).cloned())
                .unwrap_or_default(),
            _ => Bindings::new(),
        }
    };
    for (_, expression) in function.expressions.iter() {
        if let naga::Expression::ImageSample { image, sampler, .. } = *expression {
            let samplers = bound(sampler, given);
            for texture in bound(image, given) {
                met.extend(samplers.iter().map(|sampler| (texture, *sampler)));
            }
        }
    }
    let mut blocks = vec![&function.body];
    while let Some(block) = blocks.pop() {
        for statement in block.iter() {
            match statement {
                naga::Statement::Block(inner) => blocks.push(inner),
                naga::Statement::If { accept, reject, .. } => blocks.extend([accept, reject]),
                naga::Statement::Switch { cases, .. } => blocks.extend(cases.iter().map(|case| &case.body)),
                naga::Statement::Loop { body, continuing, .. } => blocks.extend([body, continuing]),
                naga::Statement::Call { function: callee, arguments, .. } => {
                    for (index, argument) in arguments.iter().enumerate() {
                        let found = bound(*argument, given);
                        if !found.is_empty() {
                            given.entry((*callee, index as u32)).or_default().extend(found);
                        }
                    }
                }
                _ => {}
            }
        }
    }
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
