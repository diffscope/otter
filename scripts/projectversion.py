"""Reads the version the project declares, which is the version of every package of a release.

The version of the library and of the packages released with it is stated once, in the project()
call of the top level CMakeLists.txt. The declaration lint compares the version of each package
against it and the packager names the release after it, so both read the value here rather than
keeping an expression of their own. A second expression is a second answer, and the two copies
drift until a package ships a version nobody thinks to question.
"""

import re
from pathlib import Path

# The project() call that states the version. CMake accepts the command in any case, whitespace
# between the command and its parenthesis, and a project name that is an identifier or a quoted
# string, so each of those forms is read here. The command is anchored to the start of a line,
# because a mention of it inside another command is not a declaration.
PROJECT_VERSION = re.compile(
    r'^\s*project\s*\(\s*(?:"[^"]*"|[A-Za-z_][A-Za-z0-9_+-]*)\s+VERSION\s+([0-9][0-9.]*)',
    re.IGNORECASE | re.MULTILINE)

# The whole project() call, whose arguments are read for the fields that describe the project beside
# its version. The arguments cannot contain a closing parenthesis, which ends the match.
PROJECT_CALL = re.compile(r"^\s*project\s*\(([^)]*)\)", re.IGNORECASE | re.MULTILINE | re.DOTALL)

# A keyword argument of project() and its value, which is quoted or a single word. The name of the
# project is the unkeyed first word and is read separately.
PROJECT_FIELD = re.compile(
    r"\b(NAME|VERSION|DESCRIPTION|HOMEPAGE_URL)\s+(\"[^\"]*\"|[^\s\")]+)", re.IGNORECASE)

# The name of a project, which is the first word of the call in either of the forms CMake accepts.
PROJECT_NAME = re.compile(r'\s*("[^"]*"|[A-Za-z_][A-Za-z0-9_+-]*)')

# A bracketed comment. It is removed before the line comments, because its opening line would
# otherwise be consumed as a line comment and leave its body as code.
BLOCK_COMMENT = re.compile(r"#\[\[.*?\]\]", re.DOTALL)
LINE_COMMENT = re.compile(r"#[^\n]*")


def declare(text: str) -> str | None:
    """Returns the version a CMake source declares, or None when it declares none.

    Comments are removed first, because a project() call that is commented out is not a
    declaration: a commented example above the real call would otherwise decide the version.
    """
    body = LINE_COMMENT.sub("", BLOCK_COMMENT.sub("", text))
    match = PROJECT_VERSION.search(body)
    return match.group(1) if match else None


def declare_metadata(text: str) -> dict:
    """Returns the fields a CMake source states for its project.

    The version is the one the other readers of this module take, and the remaining fields are the
    name, description and homepage of the call. A project may state any of them and the result
    carries only what the call states, so a caller that needs one field has to say what a missing
    one means. The version is absent when the call declares none, which is how the callers of
    :func:`declare` already treat a source without a version.
    """
    body = LINE_COMMENT.sub("", BLOCK_COMMENT.sub("", text))
    match = PROJECT_CALL.search(body)
    if match is None:
        return {}
    arguments = match.group(1)
    fields = {}
    name = PROJECT_NAME.match(arguments)
    if name is not None:
        fields["name"] = name.group(1).strip('"')
    for keyword, value in PROJECT_FIELD.findall(arguments):
        fields[keyword.lower()] = value.strip('"')
    return fields


def find_metadata(start: Path) -> tuple[Path, dict] | None:
    """Returns the nearest directory at or above \\a start that declares a project, and its fields.

    The walk and the rules for passing over a directory are those of :func:`find`, whose version is
    the ``version`` of the fields read here, so a tree has one project for both readers.
    """
    directory = Path(start)
    for candidate in [directory, *directory.parents]:
        manifest = candidate / "CMakeLists.txt"
        if not manifest.is_file():
            continue
        try:
            text = manifest.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        fields = declare_metadata(text)
        if "version" in fields:
            return candidate, fields
    return None


def find(start: Path) -> tuple[Path, str] | None:
    """Returns the nearest directory at or above \\a start that declares a project version.

    The nearest one wins, because a nested project states the version of what is built inside it
    and the directory of a package is the innermost statement of the tree it belongs to. A
    CMakeLists.txt that declares no version, and one that cannot be read, are passed over for the
    next directory above them.

    :returns: the directory and the version it declares, or None when no directory at or above
              \\a start declares one.
    """
    found = find_metadata(start)
    return (found[0], found[1]["version"]) if found is not None else None


def release_tag(version: str) -> str:
    """Returns the release tag of a version, which drops its trailing zero components.

    The tag names the release, and zero components at the end of a version add nothing to the name:
    0.1.0.0 is published as models-v0.1, which is the form the documentation and the release notes
    use. A version of nothing but zeros keeps one component, because a tag without a number would
    name no version at all.
    """
    parts = version.split(".")
    while len(parts) > 1 and not parts[-1].strip("0"):
        parts.pop()
    return "models-v" + ".".join(parts)
