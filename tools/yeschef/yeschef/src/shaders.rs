//! Compiles the manifest's Slang stages to GLSL 450 and SPIR-V and packs them.

use crate::bake::write_file;
use anyhow::{Context, Result, anyhow};
use rayon::prelude::*;
use shader_slang as slang;
use shader_slang::Downcast;
use std::ffi::CString;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use yeschef_format::shaderpack::{self, Sources, Stage};

use crate::manifest::ShaderStage;

/// Slang creates a global session in about 0.2 s and a session holds about
/// 170 MB, so past a few of them the start-up costs more than the extra
/// threads save. Measured with the C++ converter this tool replaced, on 25
/// stages: 3 threads took 1.3 s, 4 took 1.4 s and 8 took 1.8 s. Raise it when
/// the shaders grow enough that compiling outweighs the start-up.
const MAX_SESSIONS: usize = 3;

/// The stages of one source file. A module loads once and each of its stages
/// compiles from it.
struct Module<'a> {
    path: &'a Path,
    stages: Vec<(usize, &'a ShaderStage<'a>)>,
}

/// What a stage compiles to.
#[derive(Clone, Copy)]
pub enum Format {
    /// GLSL 450 text.
    Glsl,
    /// SPIR-V 1.6 words, for Vulkan 1.3. Slang validates what it emits.
    Spirv,
}

pub fn pack(
    stages: &[(ShaderStage<'_>, PathBuf)],
    output: &Path,
    line_directives: bool,
) -> Result<()> {
    let glsl = compile_all(stages, line_directives, Format::Glsl)?;
    let spirv = compile_all(stages, line_directives, Format::Spirv)?;
    let mut sources = Sources::new();
    for (((stage, _), glsl), spirv) in stages.iter().zip(glsl).zip(spirv) {
        let glsl = String::from_utf8(glsl).context("Slang made GLSL that is not UTF-8")?;
        sources.insert(stage.name.to_string(), Stage { glsl, spirv });
    }
    let bytes = shaderpack::write(&sources).map_err(|error| anyhow!(error))?;
    write_file(output, &bytes)?;
    Ok(())
}

/// The code of every stage, in the order of `stages`.
pub fn compile_all(
    stages: &[(ShaderStage<'_>, PathBuf)],
    line_directives: bool,
    format: Format,
) -> Result<Vec<Vec<u8>>> {
    // First-seen order, so a run does not depend on a hash.
    let mut modules: Vec<Module> = Vec::new();
    for (i, (stage, path)) in stages.iter().enumerate() {
        match modules.iter_mut().find(|m| m.path == path) {
            Some(module) => module.stages.push((i, stage)),
            None => modules.push(Module {
                path,
                stages: vec![(i, stage)],
            }),
        }
    }

    // Includes resolve against the folder of the source file.
    let mut search: Vec<CString> = Vec::new();
    for (_, path) in stages {
        let folder = path.parent().unwrap_or(Path::new("."));
        let folder = CString::new(folder.to_string_lossy().as_bytes())?;
        if !search.contains(&folder) {
            search.push(folder);
        }
    }

    let code: Vec<Mutex<Option<Vec<u8>>>> = stages.iter().map(|_| Mutex::new(None)).collect();
    let next = AtomicUsize::new(0);
    let failed = AtomicBool::new(false);
    let workers = MAX_SESSIONS
        .min(rayon::current_num_threads())
        .min(modules.len());

    // A Slang session and what it loads belong to one thread, so each worker
    // makes its own.
    let results: Vec<Result<()>> = (0..workers)
        .into_par_iter()
        .map(|_| {
            let result = work(
                &modules,
                &search,
                line_directives,
                format,
                &next,
                &failed,
                &code,
            );
            if result.is_err() {
                failed.store(true, Ordering::SeqCst);
            }
            result
        })
        .collect();
    if let Some(error) = results.into_iter().find_map(Result::err) {
        return Err(error);
    }

    Ok(code
        .into_iter()
        .map(|code| code.into_inner().unwrap().expect("every stage compiled"))
        .collect())
}

fn work(
    modules: &[Module],
    search: &[CString],
    line_directives: bool,
    format: Format,
    next: &AtomicUsize,
    failed: &AtomicBool,
    code: &[Mutex<Option<Vec<u8>>>],
) -> Result<()> {
    // The session is made when there is work, so a worker that finds the queue
    // empty does not pay for one.
    let mut session = None;
    loop {
        if failed.load(Ordering::SeqCst) {
            return Ok(());
        }
        let index = next.fetch_add(1, Ordering::SeqCst);
        let Some(module) = modules.get(index) else {
            return Ok(());
        };
        if session.is_none() {
            session = Some(create_session(search, line_directives, format)?);
        }
        let (_, session) = session.as_ref().unwrap();

        let stem = module
            .path
            .file_stem()
            .and_then(|stem| stem.to_str())
            .context("a shader path has no name")?;
        let loaded = session
            .load_module(stem)
            .map_err(|error| anyhow!("{}: {error}", module.path.display()))?;
        for &(i, stage) in &module.stages {
            let text = compile(session, &loaded, stage)
                .with_context(|| format!("{} [{}]", module.path.display(), stage.entry_point))?;
            *code[i].lock().unwrap() = Some(text);
        }
    }
}

/// The global session must outlive the session made from it.
fn create_session(
    search: &[CString],
    line_directives: bool,
    format: Format,
) -> Result<(slang::GlobalSession, slang::Session)> {
    let global = slang::GlobalSession::new().context("unable to create a Slang session")?;
    // Release drops #line so the shipped GLSL carries no source paths. The
    // options go on the target: on the session alone Slang ignores them.
    let options = slang::CompilerOptions::default()
        .matrix_layout_column(true)
        .line_directive_mode(if line_directives {
            slang::LineDirectiveMode::Default
        } else {
            slang::LineDirectiveMode::None
        });
    let (compile_target, profile) = match format {
        Format::Glsl => (slang::CompileTarget::Glsl, "glsl_450"),
        Format::Spirv => (slang::CompileTarget::Spirv, "spirv_1_6"),
    };
    let target = slang::TargetDesc::default()
        .format(compile_target)
        .profile(global.find_profile(profile))
        .options(&options);
    let targets = [target];
    let paths: Vec<*const i8> = search.iter().map(|path| path.as_ptr()).collect();
    let desc = slang::SessionDesc::default()
        .targets(&targets)
        .search_paths(&paths)
        .options(&options);
    let session = global
        .create_session(&desc)
        .context("unable to create a Slang session")?;
    Ok((global, session))
}

fn compile(
    session: &slang::Session,
    module: &slang::Module,
    stage: &ShaderStage<'_>,
) -> Result<Vec<u8>> {
    let entry = module
        .find_entry_point_by_name(stage.entry_point)
        .with_context(|| format!("no entry point {}", stage.entry_point))?;
    let composed = session
        .create_composite_component_type(&[module.downcast().clone(), entry.downcast().clone()])
        .map_err(|error| anyhow!("{error}"))?;
    let linked = composed.link().map_err(|error| anyhow!("{error}"))?;
    let code = linked
        .entry_point_code(0, 0)
        .map_err(|error| anyhow!("{error}"))?;
    Ok(code.as_slice().to_vec())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::manifest::Manifest;

    const SPIRV_MAGIC: u32 = 0x0723_0203;

    /// The Slang sources are in the repository, so the manifest is the real one.
    fn game_stages(manifest: &Manifest) -> Vec<(ShaderStage<'_>, PathBuf)> {
        let assets = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../assets");
        manifest
            .shaders
            .as_ref()
            .expect("the manifest lists shaders")
            .stages()
            .unwrap()
            .into_iter()
            .map(|stage| {
                let path = assets.join(stage.source);
                (stage, path)
            })
            .collect()
    }

    #[test]
    fn every_game_stage_compiles_to_valid_spirv() {
        let assets = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../assets");
        let manifest = Manifest::load(&assets.join("manifest.yaml")).unwrap();
        let stages = game_stages(&manifest);
        let glsl = compile_all(&stages, false, Format::Glsl).unwrap();
        let spirv = compile_all(&stages, false, Format::Spirv).unwrap();

        assert_eq!(spirv.len(), stages.len());
        for ((stage, _), code) in stages.iter().zip(&spirv) {
            assert_eq!(code.len() % 4, 0, "{} is not whole words", stage.name);
            let magic = u32::from_le_bytes(code[..4].try_into().unwrap());
            assert_eq!(magic, SPIRV_MAGIC, "{} is not SPIR-V", stage.name);
        }
        let glsl_bytes: usize = glsl.iter().map(Vec::len).sum();
        let spirv_bytes: usize = spirv.iter().map(Vec::len).sum();
        println!(
            "{} stages, GLSL {glsl_bytes} bytes, SPIR-V {spirv_bytes} bytes",
            stages.len()
        );
    }
}
