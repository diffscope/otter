# 包与出厂声明

包是包声明加声明所引用的模型文件，源码对应的出厂声明有八份：`astraf0`、`rmvpe`、`game`、`hfa`、`tifa`、`tempo`、`key`、`ved`。已发布的最新批次 `models-v0.5` 仍只有六个包，`ved` 与 `astraf0` 不在其中：`ved` 的声明与模型已就绪，但 otter 没有服务它的解释器，`astraf0` 则在发布之后加入源码，声明、导出脚本与 provider 已就绪，尚未进入后续发布批次。**声明不入库**：本仓不含声明，只有装配与校验它们的脚本与文档，声明本身由打包时用 `--declarations <目录>` 指向打包机上的一份目录（一个变体一个子目录）。发布素材因此与本仓解耦——权重、词表与词典同样不入库：它们都是训练产物，各有自己的来源与再分发条件，与声明一起作为包发布即可，仓库的历史不必跟着模型走。`packages/` 已移出 git 跟踪（`git rm --cached` 加上 `.gitignore` 末尾的 `/packages/`）。本机若仍留着这一份，可以直接把它当作 `--declarations`。

| 声明子目录 | 契约 | 变体 | 模型（打包时复制） |
| :-- | :-- | :-- | :-- |
| `astraf0/` | `org.openvpi.otter.inference.F0` | `astraf0` | `astraf0.onnx`（由 `scripts/export-astraf0-onnx.py` 从 AstraF0 的捆绑权重导出，MIT，16 kHz，10 ms 帧，单块上限 15 s） |
| `rmvpe/` | `org.openvpi.otter.inference.F0` | `rmvpe` | `rmvpe.onnx`（16 kHz，345 MB） |
| `game/` | `org.openvpi.otter.inference.Note` | `game` | `encoder`、`segmenter`、`estimator`、`bd2dur`、`dur2bd` 五个 ONNX 模型（44.1 kHz） |
| `hfa/` | `org.openvpi.otter.inference.Align` | `hfa` | `model.onnx` 及模型自带的 `config.json`、`vocab.json` 与三部词典（44.1 kHz） |
| `tifa/` | `org.openvpi.otter.inference.Align` | `tifa` | `spectrogram`、`model`、`prepare`、`score`、`select` 五个 ONNX（由上游导出器产出）及导出的 `config.json`、`vocabulary.json` 与四本词典（48 kHz） |
| `tempo/` | `org.openvpi.otter.inference.Tempo` | `beatthis` | `model.onnx`（22.05 kHz，Beat This! small0 整图，MIT） |
| `key/` | `org.openvpi.otter.inference.Key` | `k10` | `model.onnx`（由 `scripts/export-key-onnx.py` 从 K10 权重导出，MIT；只含网络尾（输入为 `log1p(|CQT|)` 的 192 个 bin，CQT 由 `otter::cqt` 按 librosa 语义计算），`configuration` 的 `labels` 给出 24 个输出类的含义） |
| `ved/` | `org.openvpi.otter.inference.Align` | `ved` | `model.onnx` 及模型自带的 `config.json` 与 `vocabulary.json`（48 kHz，给已对齐的序列标注非语音事件），现行不发布 |

`tempo` 与 `key` 是**分析整段音频**的契约，与前面五个逐段的契约不同：它们各自返回一个结果（曲速与拍点、调性与置信度），没有帧网格。两者的权重都可以再分发（MIT），因此包内随附各自的上游许可原文：`tempo` 的 MIT 版权人是 JKU 的 Institute of Computational Perception，`key` 的 MIT 版权人是 John Hurliman（K10 权重，由 `scripts/export-key-onnx.py` 导出，该脚本把检查点旁边的 `LICENSE` 原样放进包内）。上游检查点（`.pt`）只是导出脚本的输入，不进包也不入库。

`astraf0` 是沿用现有 F0 契约的第三个变体。上游 [AstraF0](https://github.com/KdaiP/AstraF0) 的 MIT 许可明确覆盖源码与随仓的 `astraf0.pt` 权重。导出脚本把 log-mel 前端、网络、峰值解码和阈值比较折成一张 `astraf0.onnx`，并把上游 `LICENSE` 原文复制为打包输入。装配时用 `--license build/otter-astraf0/LICENSE` 将其放进包内，版权人保持为 AstraF0 contributors。上游 `.pt` 只是导出输入，不入库也不进包。脚本会对照上游 PyTorch 输出检查多种长度和阈值的基频、置信度与清浊掩码，拒绝不满足容差的导出品。该变体不新增公共旋钮，`voicingThreshold` 对应上游 `threshold`，`interpolateUnvoiced` 是宿主侧可选后处理且默认关闭，上游的 `period_weight` 保持默认值 0 不对外暴露。模型始终在 CPU 上执行。

```sh
python scripts/export-astraf0-onnx.py --upstream /path/to/AstraF0 --output build/otter-astraf0
python scripts/make-package.py --variant astraf0 --declarations packages \
    --models build/otter-astraf0 --license build/otter-astraf0/LICENSE \
    --output build/packages-astraf0 --manifest build/packages-astraf0/manifest.json
```

另有两个 ggml 变体 `game-ggml`（`Note`）与 `tifa-ggml`（`Align`），它们**不跑 ONNX 图，而是把引擎自己的 release 当包**：包内必须有引擎的可执行文件、GGUF 权重与引擎自带的 ggml 运行库，声明用 `configuration` 的 `cli`／`model`／`dictionaries` 指到它们。两者**不在 `models-v0.5` 里**，需要单独下载引擎归档（game.cpp 的 `game_ggml-<平台>-<后端>.oudep`、tifa.cpp 的 `tifa-cli-<平台>-<精度>.tar.gz`）；包里没有引擎文件时创建分析器直接失败（`cannot find the game/tifa CLI at <path>`），**不会回退到 ONNX 变体**。安装步骤、平台矩阵、运行代价与示例声明见 [GgmlProviders.md](GgmlProviders.md)。

## 包声明的形状

一个变体一个目录，`desc.json` 位于该目录的根，包的其余内容按声明写的路径摆放：

- `$version`：声明所用的规范版本，当前为 `1.0`。
- `id`：包标识，写作 `otter/<变体>`。
- `version` 与 `compatVersion`：包版本与它可以替换的版本，八个声明取值一致（见下节）。
- `runtimeLevel`：本包依赖的 synthrt Runtime 级别，当前为 `1`。
- `vendor`、`description`、`url`：发布者、介绍文字与网站，取值来自 `CMakeLists.txt` 的 `project()`（`vendor` 是包标识的命名空间 `otter`，`description` 与 `url` 是 `DESCRIPTION` 与 `HOMEPAGE_URL`）。装配时 `make-package.py` 会补齐这三项，因此各声明不必重复它们；声明里若写了与项目不同的 `vendor` 或 `url`，装配直接报错，而 `description` 可以写成本包自己的文字，缺省时用项目的那一句。
- `license`、`readme`：多语言路径，指向包内的许可协议与介绍文本，值就是包内的文件名。这两项由装配决定：`make-package.py` 只在包里确实带着 `LICENSE` 或 `README`/`README.md`/`README.txt` 时才写，`--license` 指定的文件以 `LICENSE` 落进包内；声明里写了却没有对应文件的，装配报错。
- `contributions.inference[]`：本包提供的分析模块，每项为 `id`（贡献 id，包内唯一）与 `path`（该模块的清单，相对包根，写作 `./inferences/<id>/inference.json`）。

`inferences/<id>/inference.json` 按 spec 2.4 分成两块，键的含义如下：

- `interface`、`level`、`variant`、`name`：模块实现的契约、契约级别、变体名与显示名。宿主按 `interface` 与 `level` 索取模块，`variant` 说明它由哪个变体实现。
- `exports`：契约面，宿主读取，形状由契约规定并发布为 JSON Schema（`docs/schemas/`）。每个变体都写 `sampleRate`、`channelCount` 与 `maxSegmentDuration`（Key 另有 `alternatives`），宿主据此准备音频并按上限切片；F0 另有 `interval`（帧间隔）；Note 与 Align 另有 `languages` 与 `defaultLanguage`（宿主语言的 ISO 639-3 代码，后者为未指定语言时的默认值）；Note 另有 `supportsKnownNotes`；Align 另有 `silenceLabel`，能自行检测非语音的变体（`hfa`）还写 `nonSpeechPhonemes` 与 `defaultNonSpeechPhonemes`。`knobs` 逐旋钮给出取值域与默认值，未列出的旋钮该模块不采用（`tifa` 未声明 `knobs`）。
- `configuration`：变体私有，宿主不读取，解释器据此打开模型：模型文件在包内的相对路径与变体自己的参数（astraf0 与 rmvpe 只有 `model`，game 为五张图、`timestep` 与语言编号映射，hfa 为 `model`/`config`/`vocab` 与语言编号映射，tifa 为十一处路径与语言编号映射）。

八个声明采用 `inferences/` 布局，`version` 与 `compatVersion` 取值一致，当前均为 `0.5.0.0`。这个值与库版本同源：版本在 `CMakeLists.txt` 的 `project(synthrt-otter VERSION 0.5.0.0)` 处声明一次，`make-package.py` 从那里读 `manifest.json` 的 `bundleVersion` 并打印本次发布的标签，声明 lint 用同一个值核对八个声明（漂移即报错），所以包声明的版本、批次版本与发布标签是同一个数的三种写法。`--bundle` 可以省略，给了就必须与项目版本相等，写版本 `0.5.0.0` 或写标签 `models-v0.5` 都算相等。发布标签名是该值去掉末尾的零分量得到的形式，因此 0.5.0.0 发布为 `models-v0.5`。

现行发布与历史发布如下：

| 发布标签 | 状态 | 内容 |
| :-- | :-- | :-- |
| `models-v0.5` | 最新已发布 | 六个包 `otter-game`、`otter-hfa`、`otter-key`、`otter-rmvpe`、`otter-tempo`、`otter-tifa`，版本均为 `0.5.0.0`，一份列出六者的 `manifest.json`。`ved` 与 `astraf0` 不在这个已发布批次中。 |
| `models-v0.4` | 历史 | 两个分析整段音频的包 `otter-key`、`otter-tempo`，版本均为 `0.4.0.0`，一份列出两者的 `manifest.json`。标签内容保持原样。 |
| `models-v0.1` | 历史 | 四个逐段包 `otter-game`、`otter-hfa`、`otter-rmvpe`、`otter-tifa`，版本均为 `0.1.0.0`，一份列出四者的 `manifest.json`。标签内容保持原样。 |

更早的 `models-v0.1.0.0`、`models-v0.2.0.0`、`models-v0.3.0.0` 均已删除。

版本按单调规则推进：新批次的版本高于已发布的最高批次版本，同一批次的包始终与批次同版，`key` 与 `tempo` 不再折回旧版本。源码当前仍是 `0.5.0.0`，因此本地可以装配 `otter-astraf0-0.5.0.0.zip` 做联合验证，但不得把新包补进已发布的 `models-v0.5`。正式发布先提升 `CMakeLists.txt` 的 `project(... VERSION ...)`，再把参与该批次的声明同步到该版本，然后用新的发布标签发出完整 `manifest.json`，清单列出本次发布的全部包。已发布标签及其资产不可改写，`models-v0.4` 与 `models-v0.1` 保留原内容。发布标签由版本去掉末尾的零分量得到，因此新的版本使用新的标签。

`models-v0.5` 的六个包都带 `LICENSE`。`game` 与 `tempo` 是 MIT，`key` 的权重来自 John Hurliman 的 K10（上游 MIT），`hfa` 与 `rmvpe` 是 Apache-2.0 全文，`tifa` 是 CC BY-NC-SA 4.0 全文。`hfa`、`rmvpe`、`tifa` 另带 `NOTICE`：前两者说明上游对权重本身没有给出条款，Apache-2.0 只覆盖随权重发布的推理代码，`tifa` 说明这份权重只许非商用，再分发或改编须沿用同一许可。本地装配的 `otter-astraf0` 包内附 AstraF0 的 MIT 原文，版权人为 AstraF0 contributors，代码与随仓权重均在该许可声明范围内。

把发布里的包取到本地由 `scripts/fetch-models.cmake` 承担：读 `manifest.json`、按其中记录的 SHA512 校验每个归档、解包到指定目录，**默认只列不拉**（一个 release 有数百 MB）。各 `DOTTER_FETCH_*` 设置与示例见 [README 的 Model packages 一节](../README.md#model-packages)；包内布局、版本与标签规则仍以本文档为准。

`tifa` 的权重取自 TIFA 项目自己的导出：五张 ONNX 图与导出器写出的 `config.json`、`vocabulary.json`、四本词典都不入本仓，装配时用 `--variant tifa --models` 指到那层导出目录。

`tifa` 声明四门语言（`cmn`/`yue`/`jpn`/`eng`），四门都写 `lyrics="scheme"`：歌词由调用方按该语言的 scheme 给出（拼音音节、粤拼音节、罗马字、ARPAbet 词），变体自己不做「文字 → 书写单位」的转换——包里的四本词典只做「书写单位 → 音素」这一步。`lyrics="text"` 是相反的一侧：歌词给普通文字、由变体转换（`hfa` 的英文就是这一侧）。

## 包的装配

包目录即 `desc.json` 所在的目录。`scripts/make-package.py` 按声明把模型复制到位、运行校验、打成 zip 并计算校验和：

```sh
python3 scripts/make-package.py --variant hfa \
    --declarations /path/to/declarations \
    --models /path/to/1218_hfa_model_new_dict \
    --manifest build/packages/manifest.json
```

`--declarations` 指向保存声明的目录（一个变体一个子目录；缺省指仓根下的 `packages/`，而该目录不入库）。`--models` 指向模型文件所在的目录。脚本先按文件在包内的路径查找，未找到时再按**文件名**查找；若包内两个文件同名，脚本拒绝按文件名查找，此时须按包的布局组织 `--models` 目录。同一平台上相同输入的两次打包结果逐字节一致（`scripts/test_make_package.py` 有此项断言）；zip 成员的创建系统字段已固定，压缩仍由 zlib 完成，因此跨平台的字节一致只在 zlib 版本相同时成立。产物写入 `--output`（默认 `build/packages`）：装配好的包目录、`otter-hfa-0.5.0.0.zip`，以及输出到标准输出的 manifest 片段；指定 `--manifest` 时，片段同时并入该文件。`--license` 用来在模型自带的归档里没有许可证时指定要放进包内的 `LICENSE`，`--bundle` 只声明本次发布的版本。

`--models` 是**平铺**的一层：脚本按文件名找，再把文件放到声明写的相对位置上。`tifa` 的十一个文件（五张 ONNX、导出的 `config.json` 与 `vocabulary.json`、四本词典）因此要放在同一层，词典的目录层级由声明决定：

```sh
python3 scripts/make-package.py --variant tifa \
    --declarations /path/to/declarations \
    --models /path/to/tifa-1.0-export-with-dictionaries \
    --manifest build/packages/manifest.json
```

装配的实质操作是复制声明并放入模型，手工装配与之等价。装配还会补齐 `desc.json` 里的 `vendor`、`description`、`url` 与包内实际带有的 `license`、`readme`（见上节），手工装配时要自己补上这几项：

```sh
cp -r /path/to/declarations/hfa /path/to/otter-hfa
cp /path/to/1218_hfa_model_new_dict/{model.onnx,config.json,vocab.json} /path/to/otter-hfa/
cp /path/to/1218_hfa_model_new_dict/{ds-zh-pinyin-lite,ds_cmudict-07b,japanese_dict_full}.txt /path/to/otter-hfa/
```

## 发布前校验

`make-package.py` 会自动运行以下校验；手工装配时不得省略。声明可以脱离模型单独检查，用 `--declarations-only` 只检查声明本身，不打开声明引用的任何文件：

```sh
python3 scripts/check-declarations.py --declarations-only /path/to/declarations
```

`errors` 必须为 0。参数给出保存声明的目录时，lint 把它当作一组包，逐个子目录（各自有 `desc.json`）检查，上面一条命令即检查八个声明。目录不在任何含 `CMakeLists.txt` 的树内时加 `--no-project`，版本核对随之降为警告。完整模式检查以下各项：声明引用的文件均存在，`configuration` 中的键均为变体读取的键， `exports` 与 `configuration` 相互一致。这些是包声明中最易出错之处。对 `astraf0` 还要求 `maxSegmentDuration` 存在且不超过 15 秒，因为导出图按上游单块路径处理，超过一个块的内容不在该变体的承诺内。对 `hfa` 另有一组检查，所读取的均为模型自带的文件：`exports` 中的采样率须与模型 `config.json` 的 `mel_spec_config.sample_rate` 一致，声明的每种语言须有词典，非语音标签须在词表中，静音标签须在 `silent_phonemes` 中。对 `tifa` 同样另有一组检查，读的也是模型自带的文件：`exports` 中的采样率须与导出器写的 `config.json` 的 `samplerate` 一致。声明的每种语言须有自己的 `dictionary<Language>` 键且该文件在包里。`phonemes` 须与 `vocabulary.json` 中带该语言前缀的符号逐一相等（无前缀的共享符号如 `AP` 可以出现在任何语言里）。`silenceLabel` 不得与任何声明的音素重名——TIFA 的词表里没有静音符号，这个标签是它给「没有词的片段」的拼写。

## 相对路径的基准

规范 2.4 规定，相对路径以该字段所在声明文件的目录为基准。模型与声明文件不在同一目录，因此 `inferences/*/inference.json` 中的路径写作 `../../<model>.onnx`。若写作 `./<model>.onnx`，路径将指向声明文件自身的目录，校验器报告 `refers to a missing file`。
