#!/usr/bin/env python3
"""Lints analysis packages before publication.

The lint rejects every declaration that the loader or a shipped variant rejects at load, so a
package that passes the lint loads without error. It checks the exports against docs/schemas, the
configuration against the keys each variant reads, the values fixed by each variant's model (sample
rate, frame interval, one channel), the import options, and the consistency of the two blocks with
the model's own files. It also checks two properties outside the loader's rules: every file a
declaration refers to exists and is non-empty, and the package declares the version fields that
upgrades require.

Usage:

    python3 scripts/check-declarations.py [--declarations-only] [--no-project] <package directory>...

The exit status is non-zero if any error is reported. Warnings do not affect the exit status.

With --declarations-only, the lint checks the declarations alone and opens no file they refer to. A
packager runs it in this mode before the model files are in place; the model files are added when a
package is assembled.

An argument that holds no desc.json of its own is read as a collection: the packages below it are
checked, one per subdirectory holding a desc.json, which is how the declarations given on the command line
are checked in one command.

Every package repeats the version of the project it is built from, and the lint locates that project
by looking for a CMakeLists.txt at or above the package. With --no-project, a package that lies
outside any such tree is checked for everything else: a published archive that is unpacked elsewhere
has no project above it, and the absence is then reported as a warning rather than as an error.
"""

import argparse
import json
import math
import re
import pathlib
import sys
from pathlib import Path

# The scripts of this directory are not a package, so the directory goes on the path for
# projectversion, which this lint and the packager both read the project version from.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import projectversion


def load_json(path):
    """Reads a JSON file under the loader's rules (the spec 2.4 JSON profile).

    A UTF-8 BOM and `//` and `/* */` comments outside strings are accepted. A repeated key
    invalidates the document, because the value that takes effect would otherwise depend on the
    parser.
    """
    text = pathlib.Path(path).read_text(encoding="utf-8-sig")
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                raise ValueError(f"{path}: unterminated comment")
            i = j + 2
        else:
            out.append(c)
            i += 1

    def no_duplicates(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f"{path}: duplicate key {key!r}")
            result[key] = value
        return result

    return json.loads("".join(out), object_pairs_hook=no_duplicates)

CATEGORY = "inference"

F0 = "org.openvpi.otter.inference.F0"
NOTE = "org.openvpi.otter.inference.Note"
ALIGN = "org.openvpi.otter.inference.Align"
TEMPO = "org.openvpi.otter.inference.Tempo"
KEY = "org.openvpi.otter.inference.Key"

# Configuration keys of each variant that name a file, split into required and optional keys.
MODEL_KEYS = {
    (F0, "astraf0"): {"required": ["model"], "optional": []},
    (F0, "rmvpe"): {"required": ["model"], "optional": []},
    (NOTE, "game"): {
        "required": ["encoder", "segmenter", "estimator", "boundaryToDuration"],
        # The alignment model. A package without it remains usable and declares the absence
        # through exports, so the absence is not an error.
        "optional": ["durationToBoundary"],
    },
    (ALIGN, "hfa"): {
        "required": ["model", "config", "vocab"],
        "optional": [],
    },
    (ALIGN, "tifa"): {
        "required": ["spectrogram", "model", "prepare", "score", "select", "config", "vocabulary"],
        # One dictionary per declared language. Which of them a package must carry follows from
        # its exports, not from this table, so they are optional here and reached again below.
        "optional": ["dictionaryCmn", "dictionaryYue", "dictionaryJpn", "dictionaryEng"],
    },
    (ALIGN, "ved"): {
        # The annotation model reads the audio and the phoneme sequence that an aligner already
        # placed, and reports where a non-speech sound belongs. Its export is the graph, the
        # configuration the exporter writes and the vocabulary of its symbols.
        "required": ["model", "config", "vocabulary"],
        "optional": [],
    },
    (NOTE, "game-ggml"): {"required": ["cli", "model"], "optional": []},
    (ALIGN, "tifa-ggml"): {
        "required": ["cli", "model"],
        # The directory the engine's G2P configuration resolves its dictionary references
        # against. A package without it reads the dictionaries from beside the model, so it is
        # optional here. It is a directory rather than a file, and the path checks below reach it
        # through DIRECTORY_KEYS.
        "optional": ["dictionaries"],
    },
    (TEMPO, "beatthis"): {"required": ["model"], "optional": []},
    (KEY, "k10"): {"required": ["model"], "optional": []},
}

# The configuration keys of a variant whose value is a directory rather than a file. The engine
# behind the tifa-ggml variant reads a whole dictionary tree, the cpp-pinyin engine's own data
# included, so the declaration names the tree's root and the packager copies it whole.
DIRECTORY_KEYS = {
    (ALIGN, "tifa-ggml"): {"dictionaries"},
}

# The dictionary key a tifa configuration carries for each language its exports may declare.
# The model's own code for the language is a separate mapping (configuration.languages), because
# one is the file's name and the other is what the vocabulary prefixes its symbols with.
TIFA_DICTIONARIES = {
    "cmn": "dictionaryCmn",
    "yue": "dictionaryYue",
    "jpn": "dictionaryJpn",
    "eng": "dictionaryEng",
}

# The Align variants that distinguish languages, and therefore locate the dictionary of each of them
# through configuration.languages. A variant that does not distinguish languages has no such map:
# ved annotates the non-speech sounds of a sequence that is already aligned, and the Align exports
# let a module that aligns no language of its own declare no languages at all.
LANGUAGE_AGNOSTIC_ALIGN = {"ved"}

# All keys a variant's configuration may contain. The provider rejects any other key at load, so
# the lint rejects it as well.
CONFIGURATION_KEYS = {
    (F0, "astraf0"): {"model"},
    (F0, "rmvpe"): {"model"},
    (NOTE, "game"): {
        "encoder", "segmenter", "estimator", "boundaryToDuration", "durationToBoundary",
        "timestep", "languages", "scheduleStart",
    },
    (ALIGN, "hfa"): {
        "model", "config", "vocab", "languages",
    },
    (ALIGN, "tifa"): {
        "spectrogram", "model", "prepare", "score", "select", "config", "vocabulary",
        "dictionaryCmn", "dictionaryYue", "dictionaryJpn", "dictionaryEng", "languages",
    },
    (ALIGN, "ved"): {"model", "config", "vocabulary"},
    (NOTE, "game-ggml"): {"cli", "model", "languages", "timestep", "protocolVersion"},
    (ALIGN, "tifa-ggml"): {"cli", "model", "dictionaries", "languages", "protocolVersion"},
    (TEMPO, "beatthis"): {
        "model", "frames", "border", "samples", "hop", "reflectPad", "fps", "maxpoolWidth",
        "minLogit", "dedupWidth",
    },
    (KEY, "k10"): {"model", "labels", "hop"},
}

# Export values fixed by each variant's model. The interpreter rejects a declaration that
# contradicts them, because the front end of the graph runs at a single sample rate and hop size.
# Every shipped variant also feeds a single channel into its model or models.
VARIANT_FACTS = {
    (F0, "astraf0"): {"sampleRate": 16000, "interval": 0.01},
    (F0, "rmvpe"): {"sampleRate": 16000, "interval": 0.01},
    (NOTE, "game"): {"sampleRate": 44100},
    (ALIGN, "hfa"): {},
    # No fixed facts for tifa either: the audio timing comes from the export's own config.json,
    # which the align check reads, so the declaration is compared against the model rather than
    # against a constant here.
    (ALIGN, "tifa"): {},
    # The ggml variants have no fixed facts here: their model facts live in a GGUF file, which
    # this lint cannot read, and their providers drive an external tool that reads the file
    # itself. The exports therefore state the audio format from the model's own documentation, and
    # the host owns the promise.
    # No fixed facts for ved either: the variant is declared before an interpreter of this
    # repository serves it, so nothing here states the rate its model runs at and the exports carry
    # that promise.
    (ALIGN, "ved"): {},
    (NOTE, "game-ggml"): {},
    (ALIGN, "tifa-ggml"): {},
    # Both analysis variants run their graph at 22.05 kHz and feed it one channel. The channel
    # rule needs no entry here: it is checked below for every variant.
    (TEMPO, "beatthis"): {"sampleRate": 22050},
    (KEY, "k10"): {"sampleRate": 22050},
}

# The largest single-span duration each variant can process in one graph pass. Unlike the fixed
# facts above this is an upper bound, because a smaller declared span remains valid.
VARIANT_MAX_SEGMENT_DURATION = {
    (F0, "astraf0"): 15.0,
}

# The largest value the readers accept for an integer that they narrow to int.
INT_MAX = 2**31 - 1

# The largest integer that the JSON tree stores as an integer rather than as a double. The model
# vocabularies are read without narrowing to int, so their values are compared against this bound.
INT64_MAX = 2**63 - 1

# The manifest version and runtime level that the synthrt loader supports.
SUPPORTED_MANIFEST_VERSION = "1.0"
SUPPORTED_RUNTIME_LEVEL = 1

# The fields a dependency entry may carry. The loader rejects any other field.
DEPENDENCY_KEYS = {"id", "version"}

# The tonic spellings and modes that a k10 label accepts.
K10_TONICS = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}
K10_MODES = {"major", "minor"}

# The defaults of TempoPost.h for the beatthis keys that a declaration may omit. The effective
# values are checked against each other after the declared values replace these defaults.
BEATTHIS_DEFAULTS = {
    "frames": 1500,
    "border": 6,
    "samples": 662083,
    "hop": 441,
    "reflectPad": 512,
    "maxpoolWidth": 7,
    "dedupWidth": 1,
}

# The schemes the tifa variant reads for each dictionary language.
TIFA_SCHEMES_BY_LANGUAGE = {"cmn": "pinyin", "yue": "jyutping", "jpn": "romaji", "eng": "arpabet"}
TIFA_SCHEMES = set(TIFA_SCHEMES_BY_LANGUAGE.values())

# The keys of an Align languages entry, mirroring docs/schemas/align-1-exports.schema.json.
ALIGN_LANGUAGE_KEYS = {"language", "scheme", "lyrics", "phonemes"}

# Keys the aligner reads from the model's vocab.json, with the required type of each.
HFA_VOCAB_KEYS = {"vocab": dict, "silent_phonemes": list, "non_lexical_phonemes": list}

# Type of the model code to which each variant's configuration maps a language identifier. The
# game model identifies languages by integer. The hfa model identifies its dictionaries by a string
# code. In both variants configuration.languages maps host identifiers to model codes, so the lint
# checks only the type of each value.
LANGUAGE_NUMBERING = {
    (NOTE, "game"): "int",
    (ALIGN, "hfa"): "string",
    (ALIGN, "tifa"): "string",
    (NOTE, "game-ggml"): "int",
    (ALIGN, "tifa-ggml"): "string",
}

# The exports keys each contract defines, mirroring docs/schemas/<contract>-1-exports.schema.json.
EXPORTS_KEYS = {
    F0: {
        "required": {"sampleRate", "interval"},
        "optional": {"channelCount", "maxSegmentDuration", "knobs"},
        "knobs": {"voicingThreshold": "knob", "interpolateUnvoiced": "flag"},
    },
    NOTE: {
        "required": {"sampleRate"},
        "optional": {"channelCount", "maxSegmentDuration", "languages", "defaultLanguage",
                     "supportsKnownNotes", "knobs"},
        "knobs": {"boundaryThreshold": "knob", "boundaryRadius": "knob", "noteThreshold": "knob",
                  "notePresenceCutoff": "knob", "steps": "intKnob"},
    },
    ALIGN: {
        "required": {"sampleRate"},
        "optional": {"channelCount", "maxSegmentDuration", "languages", "defaultLanguage",
                     "nonSpeechPhonemes", "defaultNonSpeechPhonemes", "silenceLabel", "knobs"},
        "knobs": {"nonSpeechThreshold": "knob", "nonSpeechMinDuration": "knob",
                  "gapFill": "knob"},
    },
    TEMPO: {
        "required": {"sampleRate"},
        "optional": {"channelCount", "maxSegmentDuration"},
        "knobs": {},
    },
    KEY: {
        "required": {"sampleRate"},
        "optional": {"channelCount", "maxSegmentDuration", "alternatives"},
        "knobs": {},
    },
}

KNOWN_INTERFACES = {
    F0,
    NOTE,
    ALIGN,
    TEMPO,
    KEY,
    # Reserved. A declaration of a reserved interface is reported as unimplemented rather than as
    # an unknown contract.
    "org.openvpi.otter.inference.Transcribe",
}

IMPLEMENTED_INTERFACES = {F0, NOTE, ALIGN, TEMPO, KEY}


class Report:
    def __init__(self) -> None:
        self.errors = 0
        self.warnings = 0

    def error(self, where: str, message: str) -> None:
        print(f"error: {where}: {message}")
        self.errors += 1

    def warn(self, where: str, message: str) -> None:
        print(f"warning: {where}: {message}")
        self.warnings += 1


def check_line_endings(path: Path, report: Report) -> None:
    """Reports a declaration whose bytes carry a carriage return.

    The packager copies the declarations into the archive byte for byte and hashes those bytes into
    the manifest, so a file saved with CRLF line endings ships as it is and no other machine
    reproduces the digest of that release. Every declaration is therefore stored with LF line
    endings, and a carriage return anywhere in the file is an error.
    """
    try:
        data = pathlib.Path(path).read_bytes()
    except OSError:
        # A file that cannot be read is reported by the checks that read its text, which say what
        # the reader could not do with it.
        return
    if b"\r" in data:
        report.error(str(path), "contains a carriage return, but the line endings of a declaration "
                                "must be LF: the package is copied byte for byte and hashed, so CRLF "
                                "would be published as it is")


# The grammar of a version, which the loader applies to the version fields of a manifest.
VERSION = re.compile(r"(0|[1-9][0-9]*)(\.(0|[1-9][0-9]*)){0,3}")

# What the lint reports when no CMakeLists.txt at or above the package declares a project version.
# The declared version is then compared with nothing, which is how a package that was copied out of
# its tree ships a version no reader would question.
NO_PROJECT = ("no CMakeLists.txt at or above this package declares a project version, so the "
              "version it declares cannot be checked")
NO_PROJECT_WARNING = ("no CMakeLists.txt at or above this package declares a project version, so "
                      "the version it declares is not checked")

# The grammars synthrt's ContribLocator applies to a package id and to a contribution id.
SEGMENT = re.compile(r"[A-Za-z0-9_-]+")
PACKAGE_ID = re.compile(r"[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)*")
DOTTED_ID = re.compile(r"[A-Za-z0-9_-]+(\.[A-Za-z0-9_-]+)*")
IMPORT_ROLE = re.compile(r"[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)*")


def parse_locator(reference):
    """Splits a contribution locator as ContribLocator::fromString does.

    Returns (package_id, category, contribution), with an empty package id for a local reference,
    or None when the reference does not match the locator grammar.
    """
    if not isinstance(reference, str) or reference.count(":") != 1:
        return None
    package_id, _, path = reference.partition(":")
    if path.count("/") != 1:
        return None
    category, _, contribution = path.partition("/")
    if package_id and not PACKAGE_ID.fullmatch(package_id):
        return None
    if not DOTTED_ID.fullmatch(category) or not SEGMENT.fullmatch(contribution):
        return None
    return package_id, category, contribution


def well_formed_version(version: str) -> bool:
    """Returns whether a version matches the loader's grammar: one to four decimal components
    without leading zeros, each no larger than INT_MAX.

    The published packages use four components. The loader also accepts fewer components, and so
    does the lint, because a shorter version is not an error at load.
    """
    return (isinstance(version, str) and VERSION.fullmatch(version) is not None
            and all(int(part) <= INT_MAX for part in version.split(".")))


def positive_int(value) -> bool:
    """Returns whether the readers accept a value as a positive integer."""
    return not isinstance(value, bool) and isinstance(value, int) and 1 <= value <= INT_MAX


def finite_number(value) -> bool:
    """Returns whether a value is a finite number.

    A float may be NaN or an infinity, both of which `json.loads` accepts, and an integer too
    large for a double overflows it to an infinity. The readers refuse all of them.
    """
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return False
    try:
        return math.isfinite(float(value))
    except OverflowError:
        return False


def positive_number(value) -> bool:
    """Returns whether the readers accept a value as a finite number greater than zero."""
    return finite_number(value) and value > 0


def resolve(base: Path, value: str) -> Path:
    """Resolves a declaration path as the readers do, treating \\ as a separator in addition to /."""
    return (base / value.replace("\\", "/")).resolve()


def order(left: str, right: str) -> int:
    """Compares two versions.

    Returns a negative number if left is older than right, zero if the versions are equal, and a
    positive number if left is newer. Missing components count as zero.
    """
    a = [int(part) for part in left.split(".")] + [0] * 4
    b = [int(part) for part in right.split(".")] + [0] * 4
    a, b = a[:4], b[:4]
    return (a > b) - (a < b)


def check_knob(where: str, name: str, kind: str, value, report: Report) -> None:
    if not isinstance(value, dict):
        report.error(where, f"the knob {name} must be an object")
        return
    if kind == "flag":
        if set(value) != {"default"} or not isinstance(value["default"], bool):
            report.error(where, f"the knob {name} requires exactly one key, a boolean default")
        return
    if set(value) != {"minimum", "maximum", "default"}:
        report.error(where, f"the knob {name} requires exactly the keys minimum, maximum and default")
        return
    numeric = int if kind == "intKnob" else (int, float)
    for key, item in value.items():
        if isinstance(item, bool) or not isinstance(item, numeric):
            report.error(where, f"the knob {name}.{key} must be a{'n integer' if kind == 'intKnob' else ' number'}")
            return
        if kind == "intKnob" and not -INT_MAX <= item <= INT_MAX:
            report.error(where, f"the knob {name}.{key} is out of range")
            return
        if kind != "intKnob" and not finite_number(item):
            report.error(where, f"the knob {name}.{key} must be a finite number")
            return
    if not value["minimum"] <= value["default"] <= value["maximum"]:
        report.error(where, f"the knob {name} must have minimum <= default <= maximum")


# Grammars of a language identifier and a scheme name, identical to the grammars wolf applies.
LANGUAGE = re.compile(r"[a-z]{3}")
SCHEME = re.compile(r"[a-z0-9]+(-[a-z0-9]+)*")


def declared_languages(interface: str, exports: dict) -> list:
    """Returns the language codes listed in the exports, for either entry form of the contract."""
    languages = exports.get("languages")
    if not isinstance(languages, list):
        return []
    if interface == ALIGN:
        return [entry.get("language") for entry in languages if isinstance(entry, dict)]
    return [code for code in languages if isinstance(code, str)]


def check_align_languages(where: str, languages, report: Report) -> None:
    """Checks an Align languages array: the language, scheme, lyrics form and phonemes of each
    entry."""
    if not isinstance(languages, list):
        report.error(where, "languages must be an array of objects")
        return
    seen = set()
    for entry in languages:
        if not isinstance(entry, dict):
            report.error(where, "each entry of languages must be an object")
            continue
        for key in entry:
            if key not in ALIGN_LANGUAGE_KEYS:
                report.error(where, f"{key} is not a valid key of a languages entry")
        language, scheme = entry.get("language"), entry.get("scheme")
        if not (isinstance(language, str) and LANGUAGE.fullmatch(language)):
            report.error(where, f"{language!r} is not an ISO 639-3 code of three lowercase letters")
        if not (isinstance(scheme, str) and SCHEME.fullmatch(scheme)):
            report.error(where, f"the scheme {scheme!r} must match [a-z0-9]+(-[a-z0-9]+)*")
        if entry.get("lyrics") not in ("scheme", "text"):
            report.error(where, f"lyrics of {language} must be scheme or text")
        phonemes = entry.get("phonemes")
        if not isinstance(phonemes, list) or not phonemes \
                or not all(isinstance(x, str) and x for x in phonemes):
            report.error(where, f"the phonemes of {language} must be a non-empty list of labels")
        elif len(set(phonemes)) != len(phonemes):
            report.error(where, f"the phonemes of {language} must not repeat")
        if (language, scheme) in seen:
            report.error(where, f"languages contains {language} {scheme} twice")
        seen.add((language, scheme))


def check_exports(where: str, interface: str, exports, report: Report) -> dict:
    """Checks the exports block against the contract and returns it, or an empty dict."""
    if not isinstance(exports, dict):
        report.error(where, "requires an exports object, which declares the audio format and the knobs")
        return {}
    keys = EXPORTS_KEYS[interface]
    for key in keys["required"]:
        if key not in exports:
            report.error(where, f"the exports require {key}")
    for key in exports:
        if key not in keys["required"] | keys["optional"]:
            report.error(where, f"{key} is not an exports key of {interface}")
    for key in ("sampleRate", "channelCount", "alternatives"):
        value = exports.get(key)
        if value is not None and not positive_int(value):
            report.error(where, f"{key} must be a positive integer no larger than {INT_MAX}")
    for key in ("interval", "maxSegmentDuration"):
        value = exports.get(key)
        if value is not None and not positive_number(value):
            report.error(where, f"{key} must be a finite number greater than zero")
    if "supportsKnownNotes" in exports and not isinstance(exports["supportsKnownNotes"], bool):
        report.error(where, "supportsKnownNotes must be a boolean")
    languages = exports.get("languages")
    if languages is not None:
        if interface == ALIGN:
            check_align_languages(where, languages, report)
        elif not isinstance(languages, list) or not all(isinstance(x, str) for x in languages):
            report.error(where, "languages must be a list of ISO 639-3 codes")
        else:
            for code in languages:
                if not LANGUAGE.fullmatch(code):
                    report.error(where, f"{code!r} is not an ISO 639-3 code of three lowercase letters")
            if len(set(languages)) != len(languages):
                report.error(where, "languages must not repeat")
    listed = declared_languages(interface, exports)
    default = exports.get("defaultLanguage")
    if default is not None and not (isinstance(default, str) and LANGUAGE.fullmatch(default)):
        report.error(where, "defaultLanguage must be an ISO 639-3 code of three lowercase letters")
    elif listed and default is None:
        # The loader also rejects this case: a host may omit the language, and the language that
        # applies in that case is the declared defaultLanguage.
        report.error(where, "the exports list languages but declare no defaultLanguage")
    elif default is not None and default not in listed:
        report.error(where, f"the default language {default} is not among the listed languages")
    non_speech = exports.get("nonSpeechPhonemes")
    if non_speech is not None:
        if not isinstance(non_speech, list) or not all(isinstance(x, str) and x for x in non_speech):
            report.error(where, "nonSpeechPhonemes must be a list of non-empty identifiers")
        elif len(set(non_speech)) != len(non_speech):
            report.error(where, "nonSpeechPhonemes must not repeat")
    default_non_speech = exports.get("defaultNonSpeechPhonemes")
    if default_non_speech is not None:
        if not isinstance(default_non_speech, list):
            report.error(where, "defaultNonSpeechPhonemes must be a list")
        elif all(isinstance(label, str) for label in default_non_speech) \
                and len(set(default_non_speech)) != len(default_non_speech):
            report.error(where, "defaultNonSpeechPhonemes must not repeat")
        else:
            for label in default_non_speech:
                if label not in (non_speech or []):
                    report.error(where, f"the default non-speech phoneme {label} is not among "
                                        f"the declared nonSpeechPhonemes")
    if "silenceLabel" in exports and not (isinstance(exports["silenceLabel"], str)
                                          and exports["silenceLabel"]):
        report.error(where, "silenceLabel must be a non-empty string")
    knobs = exports.get("knobs")
    if knobs is not None:
        if not isinstance(knobs, dict):
            report.error(where, "knobs must be an object")
        else:
            for name, value in knobs.items():
                kind = keys["knobs"].get(name)
                if kind is None:
                    report.error(where, f"{name} is not a knob the {interface} contract defines")
                    continue
                check_knob(where, name, kind, value, report)
    return exports


def check_variant_facts(where: str, interface: str, variant: str, exports: dict,
                        report: Report) -> None:
    """Checks the exports against the values fixed by the variant's model.

    The variant's interpreter rejects a declaration that contradicts these values.
    """
    for key, fixed in VARIANT_FACTS[(interface, variant)].items():
        value = exports.get(key)
        if value is not None and not isinstance(value, bool) and value != fixed:
            report.error(where, f"the {variant} variant fixes {key} at {fixed}; the exports "
                                f"declare {value}")
    channels = exports.get("channelCount", 1)
    if positive_int(channels) and channels != 1:
        # The lint restates the sentence the variant's own interpreter gives, so the copy is worded
        # per variant: game's five graphs make it plural.
        models = "models" if variant == "game" else "model"
        report.error(where, f"the {variant} variant feeds its {models} one channel, and the "
                            f"exports declare {channels}")
    if limit := VARIANT_MAX_SEGMENT_DURATION.get((interface, variant)):
        value = exports.get("maxSegmentDuration")
        if value is None:
            report.error(where, f"the {variant} variant requires maxSegmentDuration no greater "
                                f"than {limit} s")
        elif positive_number(value) and value > limit:
            report.error(where, f"the {variant} variant runs one graph pass for at most {limit} s "
                                f"per segment; the exports declare {value}")
    if interface == ALIGN and "silenceLabel" not in exports:
        report.error(where, f"the {variant} variant requires silenceLabel, which separates words; "
                            f"the exports declare none")


def check_imports(where: str, imports, local: dict, dependencies: set, report: Report) -> None:
    """Checks module imports against the package descriptor and the analysis contracts.

    The loader parses every reference as a ContribLocator and rejects a non-local reference whose
    package id is not declared in dependencies. Level 1 analysis contracts define no import
    options, and the analyzer's interpreter rejects an import into this package that specifies
    any.
    """
    if imports is None:
        return
    if not isinstance(imports, list):
        report.error(where, "imports must be an array")
        return
    roles = set()
    for entry in imports:
        if not isinstance(entry, dict):
            report.error(where, "each import must be an object")
            continue
        role = entry.get("role")
        if not (isinstance(role, str) and IMPORT_ROLE.fullmatch(role)):
            report.error(where, f"the import role {role!r} must be valid segments separated by /")
        elif role in roles:
            report.error(where, f"imports contains the role {role} twice")
        else:
            roles.add(role)
        reference = entry.get("ref")
        locator = parse_locator(reference)
        if locator is None:
            report.error(where, f"the import ref {reference!r} is not a valid contribution locator")
            continue
        package_id, category, identifier = locator
        if package_id and package_id not in dependencies:
            report.error(where, f"the import of {reference} references the package {package_id}, "
                                f"which is not declared in dependencies")
        options = entry.get("options")
        if not package_id and category == CATEGORY and local.get(identifier) in KNOWN_INTERFACES:
            if options is not None and options != {}:
                report.error(where, f"the import of {reference} specifies options, but analysis "
                                    f"contracts define no import options")


def check_k10_configuration(where: str, configuration: dict, report: Report) -> None:
    """Checks the k10 configuration values against the interpreter's readers."""
    if "labels" not in configuration:
        report.error(where, "the k10 configuration requires labels, one <tonic>/<mode> per class")
    else:
        labels = configuration["labels"]
        if not isinstance(labels, list):
            report.error(where, "the k10 labels must be an array")
        elif not labels:
            report.error(where, "the k10 configuration needs at least one label")
        else:
            seen = set()
            for label in labels:
                if not isinstance(label, str) or not label:
                    report.error(where, f"each k10 label must be a non-empty string, not {label!r}")
                    continue
                tonic, separator, mode = label.partition("/")
                if not separator or tonic not in K10_TONICS or mode not in K10_MODES:
                    report.error(where, f"the k10 label {label!r} must be <tonic>/<major|minor>, "
                                        f"with tonic one of C, C#, D, D#, E, F, F#, G, G#, A, A#, B")
                    continue
                if (tonic, mode) in seen:
                    report.error(where, f"the k10 labels repeat {label}")
                seen.add((tonic, mode))
    if "hop" in configuration and not positive_int(configuration["hop"]):
        report.error(where, f"the k10 hop must be a positive integer no larger than {INT_MAX}")


def check_beatthis_configuration(where: str, configuration: dict, report: Report) -> None:
    """Checks the beatthis configuration values against the interpreter and TempoPost.h."""
    effective = {}
    for key, default in BEATTHIS_DEFAULTS.items():
        if key not in configuration:
            effective[key] = default
            continue
        value = configuration[key]
        if not positive_int(value):
            report.error(where, f"the beatthis {key} must be a positive integer no larger than "
                                f"{INT_MAX}")
            effective[key] = None
        else:
            effective[key] = value
    width = effective["maxpoolWidth"]
    if isinstance(width, int) and width % 2 == 0:
        report.error(where, "the beatthis maxpoolWidth must be odd so the filter is centered")
    if "fps" in configuration and not positive_number(configuration["fps"]):
        report.error(where, "the beatthis fps must be a finite number greater than zero")
    if "minLogit" in configuration and not finite_number(configuration["minLogit"]):
        report.error(where, "the beatthis minLogit must be a finite number")
    frames, border = effective["frames"], effective["border"]
    if isinstance(frames, int) and isinstance(border, int) and frames <= 2 * border:
        report.error(where, f"the beatthis frames ({frames}) must be greater than twice border "
                            f"({border})")
    reflect = effective["reflectPad"]
    if isinstance(reflect, int) and reflect > INT_MAX // 4:
        report.error(where, f"the beatthis reflectPad ({reflect}) must be no larger than "
                            f"{INT_MAX // 4}")


def check_declaration(path: Path, report: Report, declarations_only: bool = False,
                      local: dict = None, dependencies=None) -> None:
    where = str(path)
    check_line_endings(path, report)
    try:
        declaration = load_json(path)
    except (OSError, ValueError) as problem:
        report.error(where, f"cannot be read: {problem}")
        return
    if not isinstance(declaration, dict):
        report.error(where, "the declaration root must be an object")
        return
    if "$version" in declaration:
        report.error(where, "a module declaration must not contain $version")

    interface = declaration.get("interface")
    variant = declaration.get("variant")
    level = declaration.get("level")
    if not isinstance(interface, str) or not isinstance(variant, str):
        report.error(where, "requires string values for interface and variant")
        return
    if level != 1:
        report.error(where, f"level {level!r} is not a level this repository implements")
        return

    if interface not in KNOWN_INTERFACES:
        report.warn(where, f"{interface} is not a contract this repository defines")
        return
    if interface not in IMPLEMENTED_INTERFACES:
        report.warn(where, f"{interface} is reserved and has no implementation yet")
        return

    keys = MODEL_KEYS.get((interface, variant))
    if keys is None:
        report.warn(where, f"no variant named {variant} implements {interface} in this repository")
        return

    exports = check_exports(where, interface, declaration.get("exports"), report)
    check_variant_facts(where, interface, variant, exports, report)
    check_imports(where, declaration.get("imports"), local or {}, dependencies or set(), report)

    configuration = declaration.get("configuration")
    if not isinstance(configuration, dict):
        report.error(where, "requires a configuration object")
        return
    for key in configuration:
        if key not in CONFIGURATION_KEYS[(interface, variant)]:
            report.error(where, f"{key} is not a key the {variant} configuration reads; "
                                f"the audio format and the knobs belong in exports")
    if (interface, variant) == (KEY, "k10"):
        check_k10_configuration(where, configuration, report)
    elif (interface, variant) == (TEMPO, "beatthis"):
        check_beatthis_configuration(where, configuration, report)
    elif (interface, variant) in {(NOTE, "game-ggml"), (ALIGN, "tifa-ggml")}:
        if "protocolVersion" in configuration:
            version = configuration["protocolVersion"]
            if not positive_int(version) or version != 1:
                report.error(where, "protocolVersion must be the integer 1")

    for key in keys["required"]:
        if key not in configuration:
            report.error(where, f"the configuration requires {key}")
    for key in keys["required"] + keys["optional"]:
        value = configuration.get(key)
        if value is None:
            continue
        if not isinstance(value, str):
            report.error(where, f"{key} must be a path string")
            continue
        if declarations_only:
            continue
        target = resolve(path.parent, value)
        if key in DIRECTORY_KEYS.get((interface, variant), ()):
            if not target.is_dir():
                report.error(where, f"{key} refers to a missing directory: {value}")
        elif not target.is_file():
            report.error(where, f"{key} refers to a missing file: {value}")
        elif target.stat().st_size == 0:
            report.error(where, f"{key} refers to an empty file: {value}")

    numbering = configuration.get("languages")
    if interface == ALIGN and variant not in LANGUAGE_AGNOSTIC_ALIGN \
            and not (isinstance(numbering, dict) and numbering):
        # The aligner locates the dictionary of each language through this map, so a
        # configuration without the map cannot align any language.
        report.error(where, f"the {variant} configuration requires a non-empty languages object "
                            "that maps each language identifier in the exports to a model code")
    if (interface, variant) in LANGUAGE_NUMBERING:
        kind = LANGUAGE_NUMBERING[(interface, variant)]
        if numbering is not None and not isinstance(numbering, dict):
            report.error(where, "languages must be an object that maps language identifiers to model codes")
            numbering = {}
        elif isinstance(numbering, dict):
            for name, value in numbering.items():
                if kind == "int" and (isinstance(value, bool) or not isinstance(value, int)
                                      or value < 0 or value > INT_MAX):
                    report.error(where, f"the model code of {name} must be a non-negative 32-bit "
                                        "integer")
                if kind == "string" and not (isinstance(value, str) and value):
                    report.error(where, f"the model code of {name} must be a non-empty string")
        # The two blocks must agree: every language listed in the exports requires a model code.
        # The provider rejects the same inconsistency at load. The lint reports it before
        # publication.
        declared = declared_languages(interface, exports)
        for language in declared:
            if isinstance(numbering, dict) and language not in numbering:
                report.error(where, f"the exports list {language}, but the configuration maps it "
                                    f"to no model code")
        # The game variant rejects this case at load: a model that numbers its languages has no
        # neutral fallback number, and without listed languages an execution has no number to
        # pass to the model.
        if interface == NOTE and numbering and not declared:
            report.error(where, "the configuration maps languages, but the exports list none")

    if interface == NOTE:
        timestep = configuration.get("timestep")
        if timestep is not None and not positive_number(timestep):
            report.error(where, "timestep must be a finite number greater than zero")
        start = configuration.get("scheduleStart")
        if start is not None and (not finite_number(start) or not 0 <= start <= 1):
            report.error(where, "scheduleStart must be a finite number between 0 and 1")
        if variant == "game-ggml":
            # The ggml engine opens no session for the model that converts durations into
            # boundaries, so the alignment path does not exist for the variant and the exports
            # cannot promise it.
            if exports.get("supportsKnownNotes"):
                report.error(where, "the game-ggml variant cannot be conditioned on known notes, "
                                    "so the exports cannot declare supportsKnownNotes")
        else:
            if exports.get("supportsKnownNotes") and "durationToBoundary" not in configuration:
                report.error(where, "the exports declare supportsKnownNotes, but the configuration names no durationToBoundary model")
            if "durationToBoundary" in configuration and not exports.get("supportsKnownNotes"):
                report.warn(where, "the package contains an alignment model, but the exports do not declare supportsKnownNotes, so hosts never use the model")
            if "durationToBoundary" not in configuration:
                report.warn(where, "the package contains no alignment model; transcription cannot be conditioned on known notes")

    if interface == ALIGN and not declarations_only:
        check_align_declaration(where, path, variant, exports, configuration, numbering, report)


def check_align_declaration(where: str, path: Path, variant: str, exports: dict,
                            configuration: dict, numbering, report: Report) -> None:
    """Checks an Align declaration against the model files the variant reads.

    The two align variants read different exports: hfa's model carries its vocabulary, its silence
    and non-speech labels and its dictionaries inside one `vocab.json`, while tifa's export splits
    into a `config.json` for the audio timing, a `vocabulary.json` for the symbols, and dictionary
    files the declaration names itself. Each variant's check is therefore its own; what they have
    in common is that they reach files the path checks above cannot imply.
    """
    if variant == "tifa":
        check_tifa_align_declaration(where, path, exports, configuration, numbering, report)
        return
    if variant == "tifa-ggml":
        # The engine's vocabulary and G2P configuration live inside the GGUF file, which this lint
        # cannot read. The interpreter checks the declared phonemes against the model when an
        # analyzer is created.
        return
    if variant == "ved":
        # No interpreter of this repository serves the annotation variant yet, so nothing here reads
        # the export this declaration names: how its symbols relate to the declared labels is
        # checked by the variant when it arrives.
        return
    check_hfa_align_declaration(where, path, exports, configuration, numbering, report)


def check_hfa_align_declaration(where: str, path: Path, exports: dict, configuration: dict,
                                numbering, report: Report) -> None:
    """Checks an hfa declaration against the model files it points at.
    The aligner reads a vocabulary, a mel spectrogram configuration and one dictionary per
    language, all taken from the model's own export. The declaration does not name the
    dictionaries; the vocabulary names them, following the model's own convention. The path checks
    in check_declaration therefore do not cover every file a declaration depends on, and this
    function checks the remaining files.
    """
    vocab_path = configuration.get("vocab")
    config_path = configuration.get("config")
    if not isinstance(vocab_path, str) or not isinstance(config_path, str):
        return  # already reported as missing or malformed
    vocab_file = resolve(path.parent, vocab_path)
    config_file = resolve(path.parent, config_path)
    try:
        vocab = load_json(vocab_file)
        model_config = load_json(config_file)
    except (OSError, ValueError) as problem:
        report.error(where, f"cannot read the model's own files: {problem}")
        return
    if not isinstance(vocab, dict) or not isinstance(model_config, dict):
        report.error(where, "the model's vocab.json and config.json must each contain a JSON object")
        return

    mel = model_config.get("mel_spec_config")
    if not isinstance(mel, dict):
        report.error(where, "the model's config.json contains no mel_spec_config object")
        mel = {}
    for key in ("sample_rate", "hop_size"):
        if not positive_int(mel.get(key)):
            report.error(where, f"the model's mel_spec_config requires a positive integer {key}")
    if positive_int(mel.get("sample_rate")) and isinstance(exports.get("sampleRate"), int) \
            and mel["sample_rate"] != exports["sampleRate"]:
        report.error(where, f"the exports declare {exports['sampleRate']} Hz, but the model's "
                            f"config.json specifies {mel['sample_rate']} Hz")

    for key, kind in HFA_VOCAB_KEYS.items():
        if not isinstance(vocab.get(key), kind):
            report.error(where, f"the model's vocab.json requires {key} to be "
                                f"{'an array' if kind is list else 'an object'}")
    if isinstance(vocab.get("vocab"), dict):
        if not vocab["vocab"]:
            report.error(where, "the model's vocabulary is empty")
        for label, index in vocab["vocab"].items():
            if isinstance(index, bool) or not isinstance(index, int) or index < 0 \
                    or index > INT_MAX:
                report.error(where, f"the vocabulary entry {label} must map to an integer from 0 "
                                    f"to {INT_MAX}")
    for key in ("silent_phonemes", "non_lexical_phonemes"):
        if isinstance(vocab.get(key), list) and not all(isinstance(x, str) for x in vocab[key]):
            report.error(where, f"the model's {key} must contain only strings")

    if "dictionaries" in vocab:
        dictionaries = vocab["dictionaries"]
        if not isinstance(dictionaries, dict):
            report.error(where, "the model's dictionaries must be an object")
            dictionaries = {}
    else:
        dictionaries = {}
    for code, name in dictionaries.items():
        if not (isinstance(name, str) and name):
            report.error(where, f"the dictionary of {code} must name a file")
    # The aligner loads a dictionary for each language the exports declare and for no other
    # language: a model code that the configuration maps for an undeclared language is never used.
    for language in declared_languages(ALIGN, exports):
        code = (numbering or {}).get(language)
        if not isinstance(code, str):
            continue
        name = dictionaries.get(code)
        if name is None:
            report.error(where, f"the model's vocabulary has no dictionary for the language "
                                f"{language} ({code})")
            continue
        dictionary = resolve(vocab_file.parent, name) if isinstance(name, str) else None
        if dictionary is None:
            report.error(where, f"the dictionary of {code} must name a file")
            continue
        if not dictionary.is_file():
            report.error(where, f"the dictionary {name} named by the vocabulary for {code} is "
                                f"missing from the directory of the vocabulary")

    labels = vocab.get("vocab")
    labels = labels if isinstance(labels, dict) else {}
    entries = exports.get("languages") if isinstance(exports.get("languages"), list) else []
    languages_seen = set()
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        language = entry.get("language")
        if language in languages_seen:
            report.error(where, f"the exports list {language} more than once, but the hfa variant "
                                f"has one dictionary per language")
        languages_seen.add(language)
        code = (numbering or {}).get(language)
        if not isinstance(code, str) or not isinstance(entry.get("phonemes"), list):
            continue
        prefix = code + "/"
        emitted = {label[len(prefix):] for label in labels if label.startswith(prefix)}
        promised = set(entry["phonemes"])
        if promised != emitted:
            report.error(where, f"the phonemes listed for {language} differ from the phonemes in "
                                f"the model vocabulary for {code}: "
                                f"not listed {sorted(emitted - promised)}, "
                                f"listed but unknown {sorted(promised - emitted)}")

    known_non_speech = vocab.get("non_lexical_phonemes")
    known_non_speech = known_non_speech if isinstance(known_non_speech, list) else []
    for label in exports.get("nonSpeechPhonemes") or []:
        if label not in known_non_speech:
            report.error(where, f"the exports declare the non-speech phoneme {label}, which is not "
                                f"among the model's non_lexical_phonemes")

    silent = vocab.get("silent_phonemes")
    silent = silent if isinstance(silent, list) else []
    label = exports.get("silenceLabel")
    if label is not None and label not in silent:
        report.error(where, f"the exports name {label} as the silence label, which is not "
                            f"among the model's silent_phonemes")
    if label is not None and label not in labels:
        report.error(where, f"the exports name {label} as the silence label, which is not a class "
                            f"of the model's vocabulary")


def check_tifa_align_declaration(where: str, path: Path, exports: dict, configuration: dict,
                                 numbering, report: Report) -> None:
    """Checks a tifa declaration against the export it points at.

    The exporter writes `config.json` holding the audio timing and `vocabulary.json` holding
    `{"symbols": {"language/phone": id}}`. The dictionaries are the declaration's own business:
    the export does not name them, so one dictionary key per declared language is required here
    for the same reason hfa's vocabulary has to name one per language.
    """
    config_path = configuration.get("config")
    vocab_path = configuration.get("vocabulary")
    if not isinstance(config_path, str) or not isinstance(vocab_path, str):
        return  # already reported as missing or malformed
    try:
        model_config = load_json((path.parent / config_path).resolve())
        vocabulary = load_json((path.parent / vocab_path).resolve())
    except (OSError, ValueError) as problem:
        report.error(where, f"cannot read the model's own files: {problem}")
        return
    if not isinstance(model_config, dict):
        report.error(where, "the model's config.json must contain a JSON object")
        model_config = {}
    if not isinstance(vocabulary, dict):
        report.error(where, "the model's vocabulary.json must contain a JSON object")
        vocabulary = {}

    rate = model_config.get("samplerate")
    if not positive_int(rate):
        report.error(where, "the model's config.json requires a positive integer samplerate")
    elif positive_int(exports.get("sampleRate")) and rate != exports["sampleRate"]:
        report.error(where, f"the exports declare {exports['sampleRate']} Hz but the model was "
                            f"exported at {rate} Hz")
    if "timestep" in model_config and not positive_number(model_config["timestep"]):
        report.error(where, "the model's config.json timestep must be a finite number greater "
                            "than zero")
    for key in ("num_mels", "vocab_size"):
        if key in model_config and not positive_int(model_config[key]):
            report.error(where, f"the model's config.json {key} must be a positive integer")

    symbols = vocabulary.get("symbols")
    if not isinstance(symbols, dict):
        report.error(where, "the model's vocabulary.json requires a symbols object")
        symbols = {}
    elif not symbols:
        report.error(where, "the model's vocabulary is empty")
    else:
        for label, index in symbols.items():
            if isinstance(index, bool) or not isinstance(index, int) \
                    or not 0 < index <= INT64_MAX:
                report.error(where, f"the vocabulary entry {label} must map to a positive integer")
    classes = model_config.get("vocab_size")
    if positive_int(classes):
        for label, index in symbols.items():
            if isinstance(index, int) and not isinstance(index, bool) and index >= classes:
                report.error(where, f"the vocabulary entry {label} is numbered {index}, but the "
                                    f"model's config.json scores {classes} classes")
    # A symbol with no language prefix belongs to no language in particular: this model uses them
    # for labels that stand outside the phoneme sets, and any language's result may carry them.
    shared = {label for label in symbols if "/" not in label}

    entries = exports.get("languages") if isinstance(exports.get("languages"), list) else []
    languages_seen = set()
    promised_anywhere = set()
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        language = entry.get("language")
        scheme = entry.get("scheme")
        if isinstance(scheme, str) and scheme not in TIFA_SCHEMES:
            report.error(where, f"the tifa variant reads the schemes pinyin, jyutping, romaji "
                                f"and arpabet, and the exports declare {scheme} for {language}")
        expected_scheme = TIFA_SCHEMES_BY_LANGUAGE.get(language)
        if isinstance(scheme, str) and scheme in TIFA_SCHEMES and expected_scheme is not None \
                and scheme != expected_scheme:
            report.error(where, f"the tifa variant reads {language} with the scheme "
                                f"{expected_scheme}, and the exports declare {scheme} for {language}")
        if language in languages_seen:
            report.error(where, f"the exports list {language} more than once")
        languages_seen.add(language)
        key = TIFA_DICTIONARIES.get(language)
        if key is None:
            # The aligner resolves the dictionary of every language its exports declare through its
            # own table of the four languages it covers (tifa/main.cpp:77-82, :1610-1619) and
            # rejects a declaration that lists another one. A language this table cannot name is
            # therefore an error rather than a case to skip: the lint promises that a package it
            # passes loads, and this one would not.
            report.error(where, f"the exports list {language}, which the tifa variant does not "
                                f"cover (it covers {', '.join(sorted(TIFA_DICTIONARIES))}), so it "
                                f"can load no dictionary for it and rejects the declaration")
        elif key not in configuration:
            report.error(where, f"the exports list {language} but the configuration carries no "
                                f"{key}")
        code = (numbering or {}).get(language)
        if not isinstance(code, str) or not isinstance(entry.get("phonemes"), list):
            continue
        if not any(label.startswith(code + "/") for label in symbols):
            report.error(where, f"the model vocabulary knows no phoneme of the language "
                                f"{language} ({code})")
        prefix = code + "/"
        emitted = {label[len(prefix):] for label in symbols if label.startswith(prefix)}
        promised = set(entry["phonemes"])
        promised_anywhere |= promised
        unknown = promised - emitted - shared
        if emitted - promised or unknown:
            report.error(where, f"the phonemes listed for {language} differ from the phonemes in "
                                f"the model vocabulary for {code}: "
                                f"not listed {sorted(emitted - promised)}, "
                                f"listed but unknown {sorted(unknown)}")

    for language, key in TIFA_DICTIONARIES.items():
        if language not in languages_seen and key in configuration:
            report.warn(where, f"the configuration carries {key} but the exports list no "
                               f"{language}")

    non_speech = exports.get("nonSpeechPhonemes")
    if isinstance(non_speech, list) and non_speech:
        report.error(where, f"the tifa model detects no non-speech sound, so the exports cannot "
                            f"promise the phoneme {non_speech[0]}")

    # The silence label is this variant's own spelling for a stretch of audio that carries no
    # token: the model has no silence symbol, so the label is checked against the phoneme sets
    # rather than against the vocabulary.
    label = exports.get("silenceLabel")
    if isinstance(label, str) and label in promised_anywhere:
        report.error(where, f"the exports name {label} as the silence label, which is also a "
                            f"phoneme of a language the exports list")


def check_display_text(where: str, field: str, value, path: bool, report: Report) -> None:
    """Checks a descriptor text field under the loader's readDisplayText rules."""
    if isinstance(value, str):
        if path and "\0" in value:
            report.error(where, f"{field} path must not contain NUL")
        return
    if not isinstance(value, dict):
        report.error(where, f"{field} must be a string or language map")
        return
    if not isinstance(value.get("_"), str):
        report.error(where, f"{field} language map requires a string _ field")
        return
    for item in value.values():
        if not isinstance(item, str):
            report.error(where, f"{field} language map values must be strings")
            return
        if path and "\0" in item:
            report.error(where, f"{field} path must not contain NUL")
            return


def check_dependencies(where: str, manifest: dict, package_id, report: Report) -> set:
    """Checks the descriptor dependencies against the loader's readDependency rules."""
    ids = set()
    if "dependencies" not in manifest:
        return ids
    dependencies = manifest["dependencies"]
    if not isinstance(dependencies, list):
        report.error(where, "dependencies must be an array")
        return ids
    for entry in dependencies:
        if not isinstance(entry, dict):
            report.error(where, "each dependency must be an object")
            continue
        for key in entry:
            if key not in DEPENDENCY_KEYS:
                report.error(where, f"{key} is not a field of a dependency, which carries only "
                                    f"id and version")
        dependency_id = entry.get("id")
        if not (isinstance(dependency_id, str) and PACKAGE_ID.fullmatch(dependency_id)):
            report.error(where, f"the dependency id {dependency_id!r} must be segments of letters, "
                                f"digits, _ and - separated by /")
        else:
            if dependency_id == package_id:
                report.error(where, f"the package depends on itself ({dependency_id})")
            if dependency_id in ids:
                report.error(where, f"dependencies contains {dependency_id} twice")
            ids.add(dependency_id)
        dependency_version = entry.get("version")
        if not well_formed_version(dependency_version):
            report.error(where, "a dependency requires a version of one to four numbers without "
                                "leading zeros")
    return ids


def check_package(root: Path, report: Report, declarations_only: bool = False,
                  require_project: bool = True, warn_without_project: bool = False) -> None:
    """Checks one package directory and its declarations.

    :param require_project: whether a package with no project version above it is an error. Every
                            package repeats the version of the project it is built from, so a tree
                            that declares none leaves the declared value unchecked.
    :param warn_without_project: whether that finding is reported as a warning instead. It applies
                                 when require_project is false, and it is what the CLI reports for
                                 a published package that is checked outside its own tree.
    """
    where = str(root)
    desc = root / "desc.json"
    if not desc.is_file():
        report.error(where, "has no desc.json")
        return
    check_line_endings(desc, report)
    try:
        manifest = load_json(desc)
    except (OSError, ValueError) as problem:
        report.error(str(desc), f"cannot be read: {problem}")
        return
    if not isinstance(manifest, dict):
        report.error(str(desc), "the declaration root must be an object")
        return

    if "$version" not in manifest:
        report.error(str(desc), "requires a $version of 1.0")
    elif not well_formed_version(manifest["$version"]):
        report.error(str(desc), "$version must be a version of one to four numbers without "
                                "leading zeros")
    elif order(manifest["$version"], SUPPORTED_MANIFEST_VERSION) != 0:
        report.error(str(desc), f"$version {manifest['$version']} is not the supported manifest "
                                f"version {SUPPORTED_MANIFEST_VERSION}")
    if "runtimeLevel" not in manifest:
        report.error(str(desc), "requires a runtimeLevel")
    elif not positive_int(manifest["runtimeLevel"]):
        report.error(str(desc), f"runtimeLevel must be a positive integer no larger than {INT_MAX}")
    elif manifest["runtimeLevel"] > SUPPORTED_RUNTIME_LEVEL:
        report.error(str(desc), f"runtimeLevel {manifest['runtimeLevel']} requires a newer runtime, "
                                f"but this loader supports {SUPPORTED_RUNTIME_LEVEL}")

    for field in ("name", "vendor", "description"):
        if field in manifest:
            check_display_text(str(desc), field, manifest[field], False, report)
    for field in ("readme", "license"):
        if field in manifest:
            check_display_text(str(desc), field, manifest[field], True, report)
    if "url" in manifest and not isinstance(manifest["url"], str):
        report.error(str(desc), "url must be a string")

    identifier = manifest.get("id")
    if not (isinstance(identifier, str) and PACKAGE_ID.fullmatch(identifier)):
        report.error(str(desc), f"the package id {identifier!r} must be segments of letters, "
                                f"digits, _ and - separated by /")
    dependencies = check_dependencies(str(desc), manifest, identifier, report)

    version = manifest.get("version")
    if not well_formed_version(version):
        report.error(str(desc), "requires a version of one to four numbers without leading zeros")
    else:
        compat = manifest.get("compatVersion")
        if compat is None:
            # A package without compatVersion declares compatibility with no earlier version, so
            # a host that depends on the package cannot accept a newer build. The field costs
            # nothing before publication and is expensive to add after packages are distributed.
            report.warn(str(desc), "declares no compatVersion; hosts cannot accept upgrades of "
                                   "this package")
        elif not well_formed_version(compat):
            report.error(str(desc), "compatVersion must be a version of one to four numbers "
                                    "without leading zeros")
        elif order(compat, version) > 0:
            report.error(str(desc), f"compatVersion {compat} is newer than version {version}")

        project = projectversion.find(root)
        if project is None:
            if require_project:
                report.error(where, NO_PROJECT)
            elif warn_without_project:
                report.warn(where, NO_PROJECT_WARNING)
        elif project[1] != version:
            report.error(str(desc), f"declares version {version} while the project it is built from "
                                    f"declares {project[1]}")

    contributions = manifest.get("contributions", {})
    if not isinstance(contributions, dict):
        report.error(str(desc), "contributions must be an object")
        return
    for category, value in contributions.items():
        if not DOTTED_ID.fullmatch(category):
            report.error(str(desc), f"contributions contains an invalid category {category!r}")
        elif not isinstance(value, list):
            report.error(str(desc), f"the contribution category {category} must be an array")
    entries = contributions.get(CATEGORY)
    if not entries:
        report.error(str(desc), "declares no inference modules")
        return
    if not isinstance(entries, list):
        report.error(str(desc), f"the {CATEGORY} contribution category must be an array")
        return
    seen = set()
    declarations = []
    for entry in entries:
        if not isinstance(entry, dict):
            report.error(str(desc), "each contribution entry must be an object")
            continue
        identifier = entry.get("id")
        if not identifier:
            report.error(str(desc), "a contribution entry has no id")
            continue
        if not (isinstance(identifier, str) and SEGMENT.fullmatch(identifier)):
            report.error(str(desc), f"the contribution id {identifier!r} must be letters, "
                                    f"digits, _ and -")
            continue
        if identifier in seen:
            report.error(str(desc), f"two contributions share the id {identifier}")
        seen.add(identifier)
        relative = entry.get("path")
        if not isinstance(relative, str) or not relative:
            report.error(str(desc), f"{identifier} has no declaration path")
            continue
        if "\0" in relative:
            report.error(str(desc), f"{identifier} has a declaration path that contains NUL")
            continue
        declaration = resolve(root, relative)
        if not declaration.is_file():
            report.error(str(desc), f"{identifier} refers to a missing declaration")
            continue
        declarations.append((identifier, declaration))

    # Interface of every module in this package, used to check an import into the package against
    # the contract of its target.
    local = {}
    for identifier, declaration in declarations:
        try:
            interface = load_json(declaration).get("interface")
        except (OSError, ValueError, AttributeError):
            interface = None
        local[identifier] = interface
    for identifier, declaration in declarations:
        check_declaration(declaration, report, declarations_only, local, dependencies)


def packages_below(root: Path) -> list:
    """Returns the package directories a path names.

    A path that holds a desc.json is one package, which is how a single package is checked. Any
    other directory is read as a collection, one package per subdirectory holding a desc.json,
    because the declarations of a repository are kept that way and naming the collection is how a
    release checks all of them in one command.
    """
    if (root / "desc.json").is_file():
        return [root]
    try:
        children = sorted(root.iterdir())
    except OSError:
        # A directory that cannot be listed names no package, which the caller reports as such
        # rather than failing on the way to the message.
        return []
    return [child for child in children if (child / "desc.json").is_file()]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("packages", nargs="+", type=Path,
                        help="package directory, the directory that contains desc.json, or a "
                             "directory holding one subdirectory per package")
    parser.add_argument("--declarations-only", action="store_true",
                        help="check the declarations without opening the files they refer to")
    parser.add_argument("--no-project", action="store_true",
                        help="a package outside the tree that declares the project version is warned "
                             "about instead of rejected, which is how a published package is checked")
    args = parser.parse_args()

    report = Report()
    checked = 0
    for given in args.packages:
        if not given.is_dir():
            report.error(str(given), "is not a directory")
            continue
        roots = packages_below(given)
        if not roots:
            report.error(str(given), "has no desc.json and holds no package below it")
            continue
        for root in roots:
            check_package(root, report, args.declarations_only,
                          require_project=not args.no_project,
                          warn_without_project=args.no_project)
        checked += len(roots)

    print(f"checked {checked} package(s): {report.errors} error(s), {report.warnings} warning(s)")
    return 1 if report.errors else 0


if __name__ == "__main__":
    sys.exit(main())
