# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "clang>=19,<20",
#   "watchfiles>=1,<2",
# ]
# ///
"""Generates lpg::TypeMeta specializations for types annotated with LPG_ENTITY, LPG_MESSAGE or LPG_REFLECT.

For every header, writes <header path relative to --base-dir>.gen.hpp into --out-dir, plus
lpg_generated/<name>.types.hpp, which includes them all and registers the types.

The arguments are written by lpg_generate_reflection() in cmake/LpgCodegen.cmake, and the build passes them
as @file. To keep a build directory's output current while editing:

    uv run --script lpg_codegen.py --watch <build directory>
"""
from __future__ import annotations

import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile
import time
import traceback
from dataclasses import dataclass, field
from pathlib import Path

from clang import cindex
from clang.cindex import AccessSpecifier, CursorKind, TranslationUnit, TypeKind

KINDS = {"lpg.entity": "entity", "lpg.message": "message", "lpg.reflect": "reflect"}
# the static members declared by LPG_ATTR and LPG_ATTRS; True if it holds a single attribute rather than a tuple
ATTRIBUTES = {"lpg.attr": True, "lpg.attrs": False}

RECORDS = {CursorKind.STRUCT_DECL, CursorKind.CLASS_DECL}
TEMPLATES = {CursorKind.CLASS_TEMPLATE, CursorKind.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
REFERENCES = {TypeKind.LVALUEREFERENCE, TypeKind.RVALUEREFERENCE}

# declarations only: function bodies are of no interest and may use generated code
SKIP_BODIES = TranslationUnit.PARSE_SKIP_FUNCTION_BODIES
# for watch mode: a precompiled preamble is what makes reparsing fast
KEEP_PREAMBLE = (SKIP_BODIES
                 | TranslationUnit.PARSE_PRECOMPILED_PREAMBLE
                 | 0x100)  # CXTranslationUnit_CreatePreambleOnFirstParse


class CodegenError(Exception):
    pass


class Reconfigured(Exception):
    """CMake changed the configuration, so what was about to be written may be out of date."""


@dataclass
class Record:
    kind: str
    name: str
    qualified: str
    namespace: str
    header: str
    # (name, attributes), an attribute being (name of the static member, whether it is a single one)
    fields: list[tuple[str, list[tuple[str, bool]]]] = field(default_factory=list)
    handles: list[str] = field(default_factory=list)             # qualified message type names
    deps: dict[str, str] = field(default_factory=dict)           # annotated type -> header declaring it
    params: list[str] = field(default_factory=list)              # types of the template parameters


def normalize(path: str | os.PathLike) -> str:
    return os.path.normcase(os.path.abspath(path))


def fail(cursor, message: str):
    location = cursor.location
    raise CodegenError(f"{location.file}:{location.line}:{location.column}: error: {message}")


def annotations(cursor) -> list[str]:
    return [child.spelling for child in cursor.get_children() if child.kind == CursorKind.ANNOTATE_ATTR]


def lineage(cursor) -> list:
    """The declaration and everything it is nested in, outermost first."""
    result = []
    while cursor is not None and cursor.kind != CursorKind.TRANSLATION_UNIT:
        if cursor.kind not in (CursorKind.LINKAGE_SPEC, CursorKind.UNEXPOSED_DECL):
            result.append(cursor)
        cursor = cursor.semantic_parent
    return result[::-1]


def qualified_name(cursor) -> str:
    return "::".join(part.spelling for part in lineage(cursor))


def is_anonymous_member(cursor) -> bool:
    """True for `union { ... };`, whose members belong to the enclosing class. The Python binding of
    this function is missing, and Cursor.is_anonymous() is also true for `struct { ... } named;`."""
    return bool(cindex.conf.lib.clang_Cursor_isAnonymousRecordDecl(cursor))


class Extractor:
    """Collects the annotated types declared in the given headers of one translation unit."""

    def __init__(self, headers: set[str]):
        self.headers = headers
        self.records: list[Record] = []

    def visit(self, cursor):
        for child in cursor.get_children():
            file = child.location.file
            if file is None or normalize(file.name) not in self.headers:
                continue
            if child.kind in TEMPLATES and any(a in KINDS for a in annotations(child)):
                if child.kind != CursorKind.CLASS_TEMPLATE or [KINDS.get(a) for a in annotations(child)] != ["message"]:
                    fail(child, f"the only templates which can be annotated are messages: '{child.spelling}'")
                self.add(child, "message", normalize(file.name))
            if child.kind in RECORDS and child.is_definition():
                kinds = [KINDS[a] for a in annotations(child) if a in KINDS]
                if len(kinds) > 1:
                    fail(child, f"'{child.spelling}' has conflicting annotations")
                if kinds:
                    self.add(child, kinds[0], normalize(file.name))
            if child.kind in RECORDS | {CursorKind.NAMESPACE, CursorKind.LINKAGE_SPEC, CursorKind.UNEXPOSED_DECL}:
                self.visit(child)

    def add(self, cursor, kind: str, header: str):
        namespaces = []
        for part in lineage(cursor):
            if part.kind == CursorKind.NAMESPACE:
                if not part.spelling:
                    fail(cursor, f"'{cursor.spelling}' is in an anonymous namespace, so generated code cannot name it")
                namespaces.append(part.spelling)
            elif part.kind not in RECORDS and part != cursor:
                fail(cursor, f"'{cursor.spelling}' is local to a function or template")
            elif part.access_specifier in (AccessSpecifier.PRIVATE, AccessSpecifier.PROTECTED):
                fail(cursor, f"'{cursor.spelling}' is not public")
        if cursor.get_num_template_arguments() > 0:
            fail(cursor, f"template specializations cannot be annotated: '{cursor.spelling}'")

        record = Record(kind, cursor.spelling, qualified_name(cursor), "::".join(namespaces), header)
        attributes = []  # waiting for the data member they belong to
        for child in cursor.get_children():
            if child.kind in (CursorKind.TEMPLATE_TYPE_PARAMETER, CursorKind.TEMPLATE_TEMPLATE_PARAMETER):
                fail(child, f"'{record.name}': only integral and enum template parameters are supported")
            if child.kind == CursorKind.TEMPLATE_NON_TYPE_PARAMETER:
                kind_of_param = child.type.get_canonical()
                spelling = kind_of_param.spelling
                record.params.append(f"::{spelling}" if kind_of_param.kind == TypeKind.ENUM else spelling)
                continue
            attribute = next((ATTRIBUTES[a] for a in annotations(child) if a in ATTRIBUTES), None)
            if child.kind == CursorKind.VAR_DECL and attribute is not None:
                if record.params:
                    fail(child, f"'{record.name}': attributes are not supported in templates")
                attributes.append(self.attribute(record, child, single=attribute))
                continue
            # the type of the member may be declared along with it
            between = RECORDS | {CursorKind.UNION_DECL, CursorKind.ENUM_DECL, CursorKind.CXX_ACCESS_SPEC_DECL,
                                 CursorKind.ANNOTATE_ATTR, CursorKind.FIELD_DECL}
            if attributes and child.kind not in between:
                fail(child, "LPG_ATTR must be directly followed by a data member")
            if child.kind in RECORDS | {CursorKind.UNION_DECL} and is_anonymous_member(child):
                fail(child, f"anonymous unions and structs are not supported (in '{record.name}')")
            elif child.kind == CursorKind.FIELD_DECL:
                self.add_field(record, child, attributes)
                attributes = []
            elif child.kind == CursorKind.CXX_BASE_SPECIFIER:
                self.check_base(record, child)
            elif (kind == "entity" and child.spelling == "msg"
                  and child.kind in (CursorKind.CXX_METHOD, CursorKind.FUNCTION_TEMPLATE)):
                self.add_handler(record, child)
        if attributes:
            fail(cursor, f"'{record.name}': LPG_ATTR must be directly followed by a data member")
        self.records.append(record)

    def attribute(self, record: Record, cursor, single: bool) -> tuple[str, bool]:
        if cursor.access_specifier != AccessSpecifier.PUBLIC:
            fail(cursor, f"attributes in '{record.name}' are not public")
        if single and "initializer_list" in cursor.type.get_canonical().spelling:
            fail(cursor, "use LPG_ATTRS() to give several attributes")
        return cursor.spelling, single

    def add_field(self, record: Record, cursor, attributes: list[tuple[str, bool]]):
        if cursor.access_specifier != AccessSpecifier.PUBLIC:
            fail(cursor, f"'{record.name}::{cursor.spelling}' is not public")
        if cursor.is_bitfield():
            fail(cursor, f"bit-fields are not supported: '{record.name}::{cursor.spelling}'")
        if cursor.type.get_canonical().kind in REFERENCES:
            fail(cursor, f"reference members are not supported: '{record.name}::{cursor.spelling}'")
        record.fields.append((cursor.spelling, attributes))

        element = cursor.type.get_canonical()
        while element.kind == TypeKind.CONSTANTARRAY:
            element = element.element_type.get_canonical()
        # a managed component has to be registered first too
        if element.get_num_template_arguments() == 1 and qualified_name(element.get_declaration()) == "lpg::Managed":
            element = element.get_template_argument_type(0).get_canonical()
        definition = element.get_declaration().get_definition()
        if definition is not None and any(a in KINDS for a in annotations(definition)):
            self.add_dependency(record, definition)

    def check_base(self, record: Record, specifier):
        base = specifier.type.get_canonical()
        declaration = base.get_declaration()
        if any(True for _ in base.get_fields()) or any(c.spelling == "msg" for c in declaration.get_children()):
            fail(specifier, f"'{record.name}': base classes with data members or handlers are not supported")
        for child in declaration.get_children():
            if child.kind == CursorKind.CXX_BASE_SPECIFIER:
                self.check_base(record, child)

    def add_handler(self, record: Record, cursor):
        if cursor.kind == CursorKind.FUNCTION_TEMPLATE:
            fail(cursor, f"'{record.name}::msg' cannot be a template")
        if cursor.access_specifier != AccessSpecifier.PUBLIC:
            fail(cursor, f"'{record.name}::msg' is not public")
        params = list(cursor.get_arguments())
        if len(params) not in (1, 2):
            fail(cursor, f"'{record.name}::msg' must take (Message) or (World&, Message)")
        message = params[-1].type
        if message.kind in REFERENCES:
            message = message.get_pointee()
        declaration = message.get_canonical().get_declaration()
        # not null for a specialization of a class template, which may not have been instantiated
        template = cindex.conf.lib.clang_getSpecializedCursorTemplate(declaration)
        definition = template.get_definition() if template is not None else declaration.get_definition()
        if definition is None or "lpg.message" not in annotations(definition):
            fail(cursor, f"'{record.name}::msg' takes '{message.spelling}', which is not an LPG_MESSAGE")
        # the type of the declaration, unlike that of the parameter, is never const
        name = declaration.type.get_canonical().spelling if template is not None else qualified_name(definition)
        if name in record.handles:
            fail(cursor, f"'{record.name}' has two handlers for '{name}'")
        record.handles.append(name)
        self.add_dependency(record, definition)

    @staticmethod
    def add_dependency(record: Record, definition):
        record.deps[qualified_name(definition)] = normalize(definition.location.file.name)


def compiler_flags(compiler: str) -> list[str]:
    """Makes clang see the standard library and target of the compiler which builds the project."""
    def run(*args):
        return subprocess.run([compiler, *args], input="", capture_output=True, text=True, check=True)

    search = run("-E", "-x", "c++", "-", "-v").stderr
    block = search.split("#include <...> search starts here:")[1].split("End of search list.")[0]
    flags = [f"--target={run('-dumpmachine').stdout.strip()}"]
    for line in block.splitlines():
        if not line.strip():
            continue
        directory = Path(line.strip()).resolve()
        # GCC's private headers (builtins, intrinsics) only work with GCC; clang has its own
        if directory.name in ("include", "include-fixed") and "gcc" in directory.parts:
            continue
        flags += ["-isystem", directory.as_posix()]
    return flags


def write_if_changed(path: Path, text: str) -> bool:
    """Leaves the timestamp of unchanged outputs alone, so that nothing gets rebuilt needlessly."""
    data = text.encode()
    try:
        if path.read_bytes() == data:
            return False
    except FileNotFoundError:
        pass
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
        temporary.write(data)
    for _ in range(40):
        try:
            os.replace(temporary.name, path)
            return True
        except PermissionError:  # on Windows: a compiler or IDE has it open
            time.sleep(0.05)
    os.replace(temporary.name, path)
    return True


class Generator:
    def __init__(self, options: argparse.Namespace):
        if not cindex.Config.loaded:  # once per process
            cindex.Config.set_library_file(options.libclang)
        self.index = cindex.Index.create()
        self.name = re.sub(r"\W", "_", options.name)
        self.base_dir = Path(options.base_dir).resolve()
        self.out_dir = Path(options.out_dir).resolve()
        self.header_globs = options.header
        self.no_register_globs = options.no_register
        self.include_dirs = [Path(f[2:]).resolve() for f in options.flag if f.startswith("-I")]
        self.flags = ["-xc++", f"-std={options.std}", f"-resource-dir={options.resource_dir}",
                      *options.flag, *compiler_flags(options.compiler)]

        self.models: dict[str, list[Record]] = {}
        self.dependencies: set[str] = set()  # every file which was read
        self.units: dict[str, TranslationUnit] = {}
        self.generated = False  # whether all headers have been read successfully once
        self.is_current = lambda: True

    @property
    def index_path(self) -> Path:
        return self.out_dir / "lpg_generated" / f"{self.name}.types.hpp"

    @staticmethod
    def expand(patterns: list[str]) -> list[str]:
        return sorted({normalize(p) for pattern in patterns for p in glob.glob(pattern, recursive=True)})

    def include_path(self, header: str) -> str:
        """How the header is spelled in an #include. Our own headers are relative to the base dir, which is
        also where their generated files go. Others, such as the engine's seen from a plugin, are relative to
        the closest include dir, even if the base dir contains them."""
        path = Path(header).resolve()
        closest_first = sorted(self.include_dirs, key=lambda d: len(d.parts), reverse=True)
        for root in [self.base_dir] if header in self.models else closest_first:
            if path.is_relative_to(root):
                # keeps the case found on disk; normalize() lowercases paths on Windows
                return path.relative_to(root).as_posix()
        raise CodegenError(f"{header}: error: not inside "
                           + ("the base directory" if header in self.models else "any include directory"))

    def generated_path(self, header: str) -> str:
        return os.path.splitext(self.include_path(header))[0] + ".gen.hpp"

    # parsing

    def check(self, unit: TranslationUnit):
        errors = [d.format() for d in unit.diagnostics if d.severity >= cindex.Diagnostic.Error]
        if errors:
            raise CodegenError("\n".join(errors))

    def extract(self, unit: TranslationUnit, headers: set[str]) -> list[Record]:
        # clang recovers from errors by guessing (an unknown type becomes int) or by dropping declarations
        self.check(unit)
        extractor = Extractor(headers)
        extractor.visit(unit.cursor)
        self.dependencies |= {normalize(i.include.name) for i in unit.get_includes()} | headers
        return extractor.records

    def parse_all(self):
        """Parses every header in one translation unit, so that shared includes are only read once."""
        headers = self.expand(self.header_globs)
        umbrella = str(self.out_dir / "__umbrella.cpp")
        source = "".join(f'#include "{Path(h).as_posix()}"\n' for h in headers)
        unit = self.index.parse(umbrella, self.flags, unsaved_files=[(umbrella, source)], options=SKIP_BODIES)
        records = self.extract(unit, set(headers))
        self.models = {h: [r for r in records if r.header == h] for h in headers}

    def parse_one(self, header: str) -> list[Record]:
        unit = self.units.get(header)
        if unit is None:
            unit = self.units[header] = self.index.parse(header, self.flags, options=KEEP_PREAMBLE)
        else:
            unit.reparse(options=KEEP_PREAMBLE)
        return self.extract(unit, {header})

    # output

    def render_header(self, header: str, records: list[Record]) -> str:
        source = self.include_path(header)
        dependencies = sorted({self.generated_path(h) for r in records for h in r.deps.values() if h != header})
        lines = [f"// Generated by tools/codegen/lpg_codegen.py from {source}. Do not edit.",
                 "#pragma once", "", "#include <tuple>", "",
                 "#include <lpg/core/meta.hpp>", f"#include <{source}>",
                 *[f"#include <{d}>" for d in dependencies]]

        for record in records:
            prefix = record.qualified.removeprefix(record.namespace + "::").replace("::", "_")
            attribute_namespace = f"{record.namespace}::lpg_attrs" if record.namespace else "lpg_attrs"
            with_attributes = [(n, a) for n, a in record.fields if a]
            if with_attributes:
                lines += ["", f"namespace {attribute_namespace} {{"]
                for name, attributes in with_attributes:
                    tuples = [f"std::make_tuple(::{record.qualified}::{member})" if single
                              else f"::{record.qualified}::{member}" for member, single in attributes]
                    value = tuples[0] if len(tuples) == 1 else f"std::tuple_cat({', '.join(tuples)})"
                    lines.append(f"    constexpr auto {prefix}_{name}() {{ return {value}; }}")
                lines += ["}"]

            type_name = f"::{record.qualified}"
            parameters = ", ".join(f"{t} P{i}" for i, t in enumerate(record.params))
            if record.params:
                arguments = ", ".join(f"P{i}" for i in range(len(record.params)))
                type_name += f"<{arguments}>"
                names = [f'    static constexpr auto nameBuffer = ::lpg::detail::templateName("{record.name}", {arguments});',
                         "    static constexpr std::string_view name {nameBuffer.data, nameBuffer.size};"]
            else:
                names = [f'    static constexpr std::string_view name = "{record.name}";']
            lines += ["", f"template<{parameters}>", f"struct lpg::TypeMeta<{type_name}> {{",
                      *names,
                      "    static constexpr auto fields = std::tuple{"]
            for name, attributes in record.fields:
                function = f"::{attribute_namespace}::{prefix}_{name}" if attributes else "::lpg::noAttributes"
                lines.append(f'        ::lpg::Field{{"{name}", &{type_name}::{name}, &{function}}},')
            lines.append("    };")
            if record.kind == "entity":
                handles = ", ".join(f"::{m}" for m in record.handles)
                lines.append(f"    using Handles = ::lpg::TypeList<{handles}>;")
            lines.append("};")
        return "\n".join(lines) + "\n"

    def render_index(self) -> str:
        skipped = set(self.expand(self.no_register_globs))
        records = {r.qualified: r for h in sorted(self.models) if h not in skipped for r in self.models[h]}

        names = set()
        for record in records.values():
            if record.kind != "reflect":
                if (record.kind, record.name) in names:
                    raise CodegenError(f"{record.header}: error: two {record.kind} types are called '{record.name}'; "
                                       "the registries identify types by unqualified name")
                names.add((record.kind, record.name))

        # an entity type is registered after the ones it contains
        ordered: list[Record] = []
        visited = set()

        def visit(record: Record):
            if record.qualified not in visited:
                visited.add(record.qualified)
                for dependency in record.deps:
                    if dependency in records:
                        visit(records[dependency])
                ordered.append(record)

        for record in records.values():
            visit(record)

        # which specializations of a template there are is not known here
        calls = [f"        types.registerMessage<::{r.qualified}>();"
                 for r in ordered if r.kind == "message" and not r.params]
        calls += [f"        types.registerEntity<::{r.qualified}>();" for r in ordered if r.kind == "entity"]

        return "\n".join([
            "// Generated by tools/codegen/lpg_codegen.py. Do not edit.",
            "#pragma once", "",
            "#include <lpg/core/Plugin.hpp>",
            *[f"#include <{self.generated_path(h)}>" for h in sorted(self.models)],
            "",
            "namespace lpg::generated {", "",
            "    /* Messages first, then entity types, each after the entity types it contains. */",
            f"    inline void register_{self.name}([[maybe_unused]] ::lpg::TypeRegistrar& types) {{",
            *calls,
            "    }", "",
            "}", "",
        ])

    def emit(self) -> int:
        """Returns the number of files which changed."""
        if not self.is_current():
            raise Reconfigured
        outputs = {self.out_dir / self.generated_path(h): self.render_header(h, r) for h, r in self.models.items()}
        outputs[self.index_path] = self.render_index()
        changed = sum(write_if_changed(path, text) for path, text in outputs.items())

        expected = {normalize(path) for path in outputs}
        for stale in self.out_dir.rglob("*.gen.hpp"):
            if normalize(stale) not in expected:
                stale.unlink(missing_ok=True)
                changed += 1
        return changed

    def write_depfile(self, path: Path):
        def escape(p):
            return str(p).replace("\\", "/").replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")

        files = sorted(self.dependencies | {normalize(__file__)})
        files = [f for f in files if os.path.isfile(f)]  # not the in-memory umbrella
        path.write_text(f"{escape(self.index_path)}: \\\n  " + " \\\n  ".join(map(escape, files)) + "\n")

    # modes

    def generate_all(self):
        start = time.perf_counter()
        self.parse_all()
        changed = self.emit()
        self.generated = True
        print(f"lpg_codegen: {self.name}: {len(self.models)} header(s), {changed} file(s) changed, "
              f"{time.perf_counter() - start:.2f} s", flush=True)

    def update(self, changed: set[str]):
        """Brings the outputs up to date after the given files were written, created or deleted."""
        start = time.perf_counter()
        headers = self.expand(self.header_globs)
        removed = set(self.models) - set(headers)

        if not self.generated or changed & (self.dependencies - set(headers) - removed):
            self.generate_all()
            return

        pending = [h for h in headers if h in changed or h not in self.models]
        if not pending and not removed:
            return
        for header in removed:
            del self.models[header]
            self.units.pop(header, None)

        done = set()
        errors = []
        while pending:
            header = pending.pop(0)
            done.add(header)
            old = self.models.get(header, [])
            try:
                self.models[header] = self.parse_one(header)
            except CodegenError as error:
                errors.append(str(error))  # the previous outputs stay
                continue
            # if types appeared or vanished, headers which refer to types declared here are out of date
            if {(r.kind, r.qualified) for r in old} != {(r.kind, r.qualified) for r in self.models[header]}:
                pending += [h for h, records in self.models.items()
                            if h not in done and h not in pending and any(header in r.deps.values() for r in records)]

        if errors:
            print("\n".join(errors), file=sys.stderr, flush=True)
        if all(h in self.models for h in headers):
            written = self.emit()
            print(f"lpg_codegen: {self.name}: {written} file(s) changed, "
                  f"{(time.perf_counter() - start) * 1000:.0f} ms", flush=True)

class Watcher:
    """Keeps the outputs of every target of one build directory current. CMake may reconfigure it meanwhile.

    It has to be a process of its own: run from a build target it would keep ninja running, which on Windows
    makes every configure of that directory fail ("failed recompaction: Permission denied").
    """

    INTERVAL = 0.5  # seconds between looks at the configuration

    def __init__(self, build_dir: Path):
        self.manifest = build_dir.resolve() / "CMakeFiles" / "lpg_codegen" / "targets.txt"

    def configuration(self) -> list[tuple[str, int, int]] | None:
        """Identifies what CMake last wrote; None while it is missing or incomplete."""
        try:
            stamp = self.manifest.stat()
            files = [self.manifest, *map(Path, filter(None, self.manifest.read_text().splitlines()))]
            return [(str(f), s.st_mtime_ns, s.st_size) for f in files for s in [f.stat()]] if stamp.st_size else None
        except OSError:
            return None

    def settled_configuration(self) -> list[tuple[str, int, int]]:
        previous = self.configuration()
        waiting = False
        while True:
            time.sleep(self.INTERVAL if previous is None else 0.2)
            current = self.configuration()
            if current is not None and current == previous:
                return current
            if current is None and not waiting:
                print(f"lpg_codegen: waiting for CMake to configure ({self.manifest})", flush=True)
                waiting = True
            previous = current

    @staticmethod
    def attempt(action):
        try:
            action()
        except Reconfigured:
            pass  # the watch loop notices and reloads
        except CodegenError as error:
            print(error, file=sys.stderr, flush=True)
        except Exception:  # eg. a directory deleted while being written to; keep watching
            traceback.print_exc()

    def load(self, configuration) -> list[Generator]:
        generators = []
        for args_file, _, _ in configuration[1:]:  # the first entry is the manifest
            def create(args_file=args_file):
                generator = Generator(parse_arguments([f"@{args_file}"]))
                generator.is_current = lambda: self.configuration() == configuration
                generators.append(generator)

            try:
                self.attempt(create)
            except SystemExit:  # argparse, which has already said why
                pass
        return generators

    def run(self):
        while True:
            configuration = self.settled_configuration()
            generators = self.load(configuration)
            for generator in generators:
                self.attempt(generator.generate_all)
            self.follow(configuration, generators)
            print("lpg_codegen: the configuration changed, reloading", flush=True)

    def follow(self, configuration, generators: list[Generator]):
        """Applies source changes until the configuration is no longer the given one."""
        from watchfiles import watch

        directories = sorted({g.base_dir for g in generators if g.base_dir.is_dir()})
        if not directories:
            while self.configuration() == configuration:
                time.sleep(self.INTERVAL)
            return
        print(f"lpg_codegen: watching {', '.join(map(str, directories))}", flush=True)
        for changes in watch(*directories, debounce=300, step=50,
                             rust_timeout=int(self.INTERVAL * 1000), yield_on_timeout=True,
                             watch_filter=lambda _, path: path.endswith((".hpp", ".h"))):
            if self.configuration() != configuration:
                return
            changed = {normalize(path) for _, path in changes}
            for generator in generators:
                if changed:
                    self.attempt(lambda: generator.update(changed))
                elif generator.generated and not generator.index_path.exists():
                    self.attempt(generator.emit)  # somebody deleted the output


def parse_arguments(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0], fromfile_prefix_chars="@",
                                     epilog="Alternatively: --watch BUILD_DIR, to regenerate on every change.")
    parser.convert_arg_line_to_args = lambda line: [line] if line.strip() else []
    parser.add_argument("--name", required=True, help="names the registration function")
    parser.add_argument("--base-dir", required=True)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--header", action="append", default=[], help="glob of headers to read")
    parser.add_argument("--no-register", action="append", default=[], help="glob of headers to leave unregistered")
    parser.add_argument("--compiler", required=True, help="the compiler which builds the project")
    parser.add_argument("--std", default="c++23")
    parser.add_argument("--libclang", required=True)
    parser.add_argument("--resource-dir", required=True, help="from 'clang -print-resource-dir'")
    parser.add_argument("--flag", action="append", default=[], help="extra -I or -D for the parser")
    parser.add_argument("--depfile")
    return parser.parse_args(argv)


def main() -> int:
    argv = sys.argv[1:]
    try:
        if argv[:1] == ["--watch"]:
            if len(argv) != 2:
                print("usage: lpg_codegen.py --watch BUILD_DIR", file=sys.stderr)
                return 2
            Watcher(Path(argv[1])).run()
        else:
            options = parse_arguments(argv)
            generator = Generator(options)
            generator.generate_all()
            if options.depfile:
                generator.write_depfile(Path(options.depfile))
    except CodegenError as error:
        print(error, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
