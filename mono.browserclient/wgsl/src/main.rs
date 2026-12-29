//! `wgsl IN.spv...` prints what does not translate, and `wgsl -o DIR IN.spv...` writes the rest.

use std::path::{Path, PathBuf};

fn main() {
    let mut out: Option<PathBuf> = None;
    let mut files = Vec::new();
    let mut arguments = std::env::args().skip(1);
    while let Some(argument) = arguments.next() {
        if argument == "-o" {
            out = arguments.next().map(PathBuf::from);
        } else {
            files.push(argument);
        }
    }
    let mut failed = 0;
    for file in &files {
        let result = std::fs::read(file)
            .map_err(|error| error.to_string())
            // A page starts a fresh module after a panic. Here the next file just goes on.
            .and_then(|words| {
                std::panic::catch_unwind(|| atomic_wgsl::translate(&words))
                    .unwrap_or_else(|_| Err("the translator panicked".into()))
            });
        match (result, &out) {
            (Ok(text), Some(folder)) => {
                let name = Path::new(file).with_extension("wgsl");
                let target = folder.join(name.file_name().unwrap_or_default());
                if let Err(error) = std::fs::write(&target, text) {
                    println!("{file}: {error}");
                    failed += 1;
                }
            }
            (Ok(_), None) => {}
            (Err(error), _) => {
                println!("{file}: {}", error.replace('\n', " "));
                failed += 1;
            }
        }
    }
    println!("{} of {} translate", files.len() - failed, files.len());
    std::process::exit(i32::from(failed != 0));
}
