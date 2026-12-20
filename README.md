# OTTER: Orchestratable Transcription, Timing and Expression Runtime

[中文](docs/README.zh_CN.md)

An analysis layer for [synthrt](https://github.com/diffscope/synthrt) that defines contracts and interpreters for inference modules producing structured annotations of audio.

synthrt defines singers and inferences, and [wolf](https://github.com/diffscope/wolf) adds languages. Neither library determines the sung content of a recording, that is, the notes, their pitches and their timing. otter provides this layer. A model that reads audio and returns a structured annotation of it is an inference module whose interface is one of the otter contracts, and a package declares it in the same way as any other module. otter adds no contribution category; the analyzers belong to the built-in synthrt `inference` category, as the wolf G2P and S2P modules do.

otter contains no executable. It is a library that an editor or a tool embeds alongside synthrt.

## The Analysis Module

A package listing an analyzer in its `desc.json`:

```json
{
  "contributions": {
    "inference": [
      { "id": "f0", "path": "./inferences/f0/inference.json" }
    ]
  }
}
```

Each entry is a path to an analysis manifest:

```json
{
  "interface": "org.openvpi.otter.inference.F0",
  "level": 1,
  "variant": "rmvpe",
  "name": "RMVPE",
  "exports": {
    "sampleRate": 16000,
    "channelCount": 1,
    "interval": 0.01,
    "maxSegmentDuration": 60,
    "knobs": {
      "voicingThreshold": { "minimum": 0.0, "maximum": 1.0, "default": 0.03 },
      "interpolateUnvoiced": { "default": true }
    }
  },
  "configuration": {
    "model": "../../rmvpe.onnx"
  }
}
```

The two blocks follow the division defined by spec 2.4. `exports` belongs to the contract: it declares the audio format that a host must prepare and the knobs that the module supports, has the same form for every variant of the interface, and is published as JSON Schema under [docs/schemas](docs/schemas). `configuration` belongs to the variant: it specifies the model paths and parameters, and no host reads it. A variant checks the two blocks against each other at load. A package that declares a sample rate its model does not support, or an alignment path without the model that performs it, is therefore rejected before any analysis runs.

Level 1 defines three contracts:

| `interface` | Produces |
| :-- | :-- |
| `org.openvpi.otter.inference.F0` | A fundamental frequency curve and a voiced flag per frame |
| `org.openvpi.otter.inference.Note` | Note intervals, optionally conditioned on notes already known |
| `org.openvpi.otter.inference.Align` | Word and phoneme intervals, for lyrics the caller already knows |

The name `org.openvpi.otter.inference.Transcribe` is reserved for a future text transcription contract.

## Host responsibilities

otter contains no audio processing code. It does not decode, resample, slice or read files, and it depends on neither ffmpeg nor libsndfile. An executive accepts one contiguous span of float PCM and the start time of that span.

The host is therefore responsible for three tasks:

+ **Resampling.** Each module declares the sample rate it requires. The rates differ between algorithms (RMVPE requires 16 kHz; the GAME note model and the HFA aligner require 44.1 kHz, the TIFA aligner 48 kHz), so the host reads the declaration instead of assuming a rate. An executive rejects audio at any other rate and never resamples implicitly, because implicit resampling would change the result without notice. Channels are the exception: an executive averages them down, because the downmix has only one possible result.
+ **Slicing.** The host divides the audio into spans and makes one call per span, and no span exceeds the `maxSegmentDuration` that the module declares.
+ **Musical time.** Every time value that otter produces is an absolute number of seconds. Ticks, tempo and tempo curves belong to the host timeline.

## Analyzer creation

A host passes the otter plugin directory, `lib/synthrt-otter/plugins/inferenceinterpreters` of the install prefix, to the inference category with `SynthUnit::setPluginPaths`, listed with the directories of dsinfer and wolf. The CMake package exports every installed plugin as an imported target, such as `synthrt::otterrmvpe`, so a CMake project that deploys the plugins, or needs their directory, reads it with `$<TARGET_FILE_DIR:synthrt::otterrmvpe>`, which also resolves the Debug tree of a vcpkg installation. An analyzer does not require an importing module: the host opens the package, obtains the module, and creates an analyzer through the contract header.

```cpp
auto spec = package.contribution(srt::InferenceCategory::NAME, "f0");
auto analyzer = otter::Api::F0::L1::Executive::create(*spec->as<srt::InferenceSpec>());
```

`Executive::create` builds the import and runtime options of the contract from the variant of the module and calls `srt::InferenceSpec::createInference`, which rejects a module of another contract before creating an inference. It then verifies that the returned executive implements the contract and rejects an executive that does not with `otter::AnalysisError::ContractViolation`. Another module can also import an analyzer through an ordinary `imports` entry with empty `options`.

## Versioning and ABI

**otter provides no ABI stability guarantee before 1.0.** Nearly every type that a host uses is a value type in a public header: every payload under `Api/` is one, and the vtable of a contract interface changes when a virtual function is added. Mixing objects compiled against two versions of these headers is undefined behavior, not a link error, and therefore produces no diagnostic. Rebuild the host whenever the otter version changes.

The code that the library and its plugins share is not part of the API. It lives in three private static libraries under `src/util`, named for what they serve: `analysisutil` holds the manifest readers and the checks of the library and every plugin, `onnxutil` the session shell of the ONNX providers, and `ggmlutil` the files and the pipes of the ggml engines. Their headers are not installed and no binary exports their functions.

## Requirements

CMake 3.20 or later (configuring needs the 3.19 the project declares; the `ctest --test-dir` used below needs 3.20), and Git, with which vcpkg and its overlays are checked out.

Every dependency, synthrt included, comes from vcpkg. Ports resolve through two overlays, searched in order: `scripts/vcpkg-ports` in this repository, then the shared overlay that `scripts/vcpkg-sources.json` specifies.

+ [synthrt](https://github.com/diffscope/synthrt), through the in-repo `synthrt-main` port, which pins a commit on the synthrt main branch
+ [stdcorelib](https://github.com/SineStriker/stdcorelib)
+ [qmsetup](https://github.com/stdware/qmsetup)

Boost.Test is needed only to build the tests.

All six shipped providers run ONNX models through dsinfer. The `synthrt-main` port always installs dsinfer, so these providers are built with it. The optional `onnx` feature (`--x-feature=onnx`) adds `synthrt-main[onnx]`, which provides ONNX Runtime. Without this feature the library and the providers still build, and packages still load, but analyzer execution is unavailable because the ONNX driver is absent. The `game-ggml` and `tifa-ggml` providers sit outside that story in both directions: they need neither dsinfer nor ONNX Runtime, and they **run** an engine executable that comes from the engine's own release rather than from this repository — unpacked from game.cpp's `.oudep` or tifa.cpp's `tifa-cli-*.tar.gz` and named by the declaration ([docs/GgmlProviders.md](docs/GgmlProviders.md)).

## Build

The dependencies are installed with [vcpkg-workspace.cmake](https://github.com/stdware/dev-scripts/blob/main/docs/about-scripts/vcpkg-workspace.md), downloaded into `scripts/`. The script checks out vcpkg and the overlays that `scripts/vcpkg-sources.json` specifies into `deps/`, and installs the dependencies there. Run the following commands from the repository root. On Windows, download the script with `powershell -Command "Invoke-WebRequest -OutFile scripts/vcpkg-workspace.cmake <url>"` in place of `curl`.

```sh
curl -fsSL -o scripts/vcpkg-workspace.cmake \
    https://raw.githubusercontent.com/stdware/dev-scripts/main/scripts/vcpkg-workspace.cmake
cmake -P scripts/vcpkg-workspace.cmake install -- --x-feature=onnx --x-feature=tests

cmake -B build/cmake -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=deps/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DVCPKG_INSTALLED_DIR=deps/vcpkg/installed \
    -DVCPKG_MANIFEST_MODE=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DOTTER_BUILD_TESTS=ON

cmake --build build/cmake
ctest --test-dir build/cmake
```

The model tests (`test_RmvpeInterpreter`, `test_GameInterpreter`, `test_HfaInterpreter`, `test_TifaInterpreter`, `test_BeatThisInterpreter` and `test_KeyInterpreter`) require fixtures, which are generated instead of committed. If the build finds a Python interpreter with the `onnx` and `numpy` modules, it generates the fixtures into the build tree as a dependency of those tests; otherwise the six tests are registered as disabled and ctest reports them as such. That decision is taken while configuring; a test that is enabled but finds its data missing at run time reports itself as skipped instead, which is a different mechanism (described below, together with the same distinction for the loading tests). The script can also be run manually:

```sh
python3 scripts/make-model-fixtures.py --output build/cmake/fixtures
```

The fixtures are real ONNX graphs with the real signatures and arithmetic in place of trained weights. They verify that the providers conform to the contract; they do not verify numerical accuracy, which requires the trained models. A test that finds no fixture, no driver plugin or no ONNX Runtime at run time exits with the status that ctest reports as skipped, never as passed.

The loading and runtime tests (`test_AnalysisLoad` and `test_AnalysisRuntime`) read a directory of packages that is not committed either. `scripts/make-test-packages.cmake` holds their contents, and one command prepares them:

```sh
cmake -DOTTER_TEST_PACKAGES_OUTPUT=build/test-packages -P scripts/make-test-packages.cmake
```

Pass the directory to the build so the tests find it, and the same command with `-DOTTER_TEST_PACKAGES_CHECK=<dir>` compares an existing directory against the script's table, reporting every file that is missing, differs or is unexpected:

```sh
cmake -B build/cmake -G Ninja \
    ... \
    -DOTTER_TEST_PACKAGES_SOURCE="$PWD/build/test-packages"
```

Without that variable the two tests exit with the status ctest reports as skipped; with it naming a directory that does not exist they fail, so a checkout that was told where the packages are and finds none cannot pass unnoticed. Note that ctest returns zero for a run whose tests skipped: it prints how many did not run at the end, but the exit status stays green, so that count is the only sign and CI must not read the status alone. Generating the directory and checking it, as CI does before configuring, is what keeps a green run from hiding tests that never ran.

## Model packages

A package is a declaration plus the model files it names, and it travels as one archive that is published with the models rather than from this repository. The release that carries them is `models-v0.5`: six packages, `otter-game`, `otter-hfa`, `otter-key`, `otter-rmvpe`, `otter-tempo` and `otter-tifa`, all at version 0.5.0.0, with a `manifest.json` that lists all six. The declarations are not tracked here; assembly reads them from the directory given as `--declarations`, and [docs/Packages.md](docs/Packages.md) is the authority on what a release contains — including the seventh declaration, `ved`, whose declaration and model are ready but which no interpreter of this repository serves yet, so it has no package in this release. Two more variants run the engines of their own releases instead of ONNX graphs and package an engine archive rather than weights; [docs/GgmlProviders.md](docs/GgmlProviders.md) describes them and the declarations under [docs/examples/packages](docs/examples/packages).

Those two — `game-ggml` and `tifa-ggml` — are a different kind of package, and it is worth saying so here rather than a link away: they drive an **external engine executable that is neither part of this repository nor of the model release**. Their packages are assembled from, and ship, an engine archive of the engine's own release (`game_ggml-<platform>-<backend>[-q8].oudep` from [game.cpp v0.1.3](https://github.com/KakaruHayate/game.cpp/releases/tag/v0.1.3), `tifa-cli-<platform>-<precision>.tar.gz` from [tifa.cpp v0.1.6](https://github.com/KakaruHayate/tifa.cpp/releases/tag/v0.1.6); tifa's q4 build is a `.oudep` of a separate release, tag [`oudep`](https://github.com/KakaruHayate/tifa.cpp/releases/tag/oudep)), and they hold the engine's executable, its GGUF weights and its ggml runtime libraries beside the declaration that names them through `cli`, `model` and `dictionaries`. Nothing falls back to the ONNX sibling: an install without the engine archive fails analyzer creation with `cannot find the game CLI at <path>` or `cannot find the tifa CLI at <path>`, so a host offers these variants only where an engine is installed. The install steps, the platform and backend matrix, and what a run costs are in [docs/GgmlProviders.md](docs/GgmlProviders.md).

An unpacked engine goes beside the declaration that names it: the examples read `../../game_ggml_cli.exe` and `../../game_medium.gguf` (game) or `../../tifa_ggml_cli.exe`, `../../models/tifa.gguf` and `../../models` (tifa), so the engine's executable, its weights and its DLLs sit next to `desc.json` in the variant's directory — `docs/examples/packages/game-ggml/` and `docs/examples/packages/tifa-ggml/` in this repository. `scripts/make-package.py` assembles a package from them with `--models` pointing at the folder the archive unpacks to — the one holding the engine's executable, which for the game `.oudep` is where the archive itself unpacks and for the tifa `.tar.gz` is the folder inside it.

> 中文说明：这两个 ggml 变体需要**单独下载引擎自己的 release**（[game.cpp v0.1.3](https://github.com/KakaruHayate/game.cpp/releases/tag/v0.1.3)、[tifa.cpp v0.1.6](https://github.com/KakaruHayate/tifa.cpp/releases/tag/v0.1.6)，tifa 的 q4 版在另一条 [oudep](https://github.com/KakaruHayate/tifa.cpp/releases/tag/oudep) 标签下）——引擎可执行文件、GGUF 权重、ggml 运行库都要随包发布；缺引擎时创建分析器直接失败，不会回退到 ONNX 变体。**解包位置**：引擎文件放在声明同级（示例读 `../../…`，即 `docs/examples/packages/<变体>/` 下），细节见 [docs/GgmlProviders.md](docs/GgmlProviders.md)。

A checkout can be given the real packages with one command, without a Python interpreter:

```sh
DOTTER_FETCH_OUTPUT=build/models DOTTER_FETCH_VARIANTS=hfa \
    cmake -P scripts/fetch-models.cmake
```

The script reads the manifest of the release, checks every archive against the SHA512 that manifest records for it, and unpacks what matches. Stating no variants only lists what the release holds, because a release is hundreds of megabytes; `DOTTER_FETCH_VARIANTS=all` takes every package, `DOTTER_FETCH_TAG` reads another release, `DOTTER_FETCH_KEEP_ARCHIVES=ON` keeps the archives beside the packages, and `DOTTER_FETCH_MANIFEST` reads a manifest that is already on disk, which is how a run works offline. Settings are read from the environment first and from cache variables second; the examples use the environment, because an untyped `-D` entry for one of these names was measured to be dropped by cmake 4.3.1.

Assembly copies the declarations, adds the model files and writes the archive, its checksum and a manifest fragment:

```sh
python3 scripts/make-package.py --variant hfa \
    --declarations /path/to/declarations \
    --models /path/to/hubertfa-v0.0.7 --manifest build/packages/manifest.json
```

Every package must pass the lint before publication:

```sh
python3 scripts/check-declarations.py <package directory>...
```

`--declarations-only` checks a declaration without opening the files it refers to, so a packager can run it before the model files are in place.

## Usage

```cmake
find_package(synthrt-otter CONFIG REQUIRED)
target_link_libraries(example synthrt::otter)
```

The analyzers are plugins located through the inference search path. A host therefore links otter only for the contract headers and the library functions that they call; linking performs no registration.

## Documentation

+ [OtterDesign.md](docs/OtterDesign.md): the design, including the layering, the contract surfaces, the host responsibilities, the decision ledger, the audits and the implementation milestones.
+ [Packages.md](docs/Packages.md): the factory declarations, the assembly of a package and the checks it must pass.
+ [GgmlProviders.md](docs/GgmlProviders.md): the Chinese original of the ggml provider document, which describes the `game-ggml` and `tifa-ggml` variants that drive the ggml engines of game.cpp and tifa.cpp as external processes.
+ [LiteIntegration.md](docs/LiteIntegration.md): the integration of otter into ds-editor-lite and the functions that ds-editor-lite no longer implements itself.
+ [plans/HfaAlign.md](docs/plans/HfaAlign.md): the implementation plan and record of the Align contract and the `hfa` variant.
+ [plans/TifaAlign.md](docs/plans/TifaAlign.md): the implementation plan and record of the `tifa` variant, including the readings of the real-weight gate.
