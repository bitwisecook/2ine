#!/usr/bin/env python3
# 2ine-derived; zlib-style license. See LICENSE.txt.
"""Generate native OS/2 export glue from module definitions, headers and guest ABI policies."""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import cast

# Export ordinals and stack argument sizes are 16-bit fields.
ORDINAL_MAX = 0xFFFF
ARGUMENT_BYTES_MAX = 0xFFFF
# Each data export starts on its own 16-byte boundary in the module's data block.
DATA_ALIGNMENT = 16


def data_slot(size: int) -> int:
    return (size + DATA_ALIGNMENT - 1) & ~(DATA_ALIGNMENT - 1)


# Module definitions (LINK386 .def files) name each DLL's exports and ordinals.
# The test module exercises native forwarder exports.
DEFINITION_GLOBS = ("os2/**/*.def", "tests/emulator/loader/natfwd/*.def")
# Headers that declare the exported C prototypes and guest data exports: the
# Toolkit-shaped public headers and the headers of non-IBM DLLs.
HEADER_GLOBS = ("os2/include/**/*.h", "os2/thirdparty/*/*.h")
# The export framework itself declares no OS/2 exports.
FRAMEWORK_HEADERS = {"export.h", "export16.h", "export32.h"}
FRAMEWORK32_INCLUDE = "os2/include/private/export32.h"
POLICIES16 = "os2/include/private/api16.json"
POLICIES32 = "os2/include/private/api32.json"
# Each DLL directory holds its definition, bindings.h and generated/<dll>-lx.h.
BINDINGS = "bindings.h"

TYPE_SIZES = {"LONG": 4, "ULONG": 4, "SHORT": 2, "USHORT": 2, "HVIO": 2, "HKBD": 2, "HMOU": 2}


@dataclass(frozen=True)
class Argument:
    type: str
    name: str

    @property
    def size(self) -> int:
        if self.type.startswith("P"):
            return 4
        if self.type not in TYPE_SIZES:
            raise ValueError(f"unknown argument type {self.type!r}")
        return TYPE_SIZES[self.type]


@dataclass(frozen=True)
class Function:
    result: str
    name: str
    arguments: tuple[Argument, ...]
    ordinal: int
    exported_name: str | None
    use16: bool
    variadic: bool = False


@dataclass(frozen=True)
class PointerPolicy:
    name: str
    size: str
    permissions: int
    kind: str
    nullable: bool


@dataclass(frozen=True)
class Abi32:
    argument_bytes: int
    callee_pop: int
    convention: str
    native_bridge: bool = False


@dataclass(frozen=True)
class DataExport:
    name: str
    ordinal: int
    size: int


Policies16 = dict[str, dict[str, tuple[PointerPolicy, ...]]]
Policies32 = dict[str, dict[str, Abi32]]


def object_fields(value: object, location: str) -> dict[str, object]:
    if not isinstance(value, dict) or not all(isinstance(key, str) for key in value):
        raise ValueError(f"{location}: expected an object with string keys")
    return cast(dict[str, object], value)


def string(value: object, location: str) -> str:
    if not isinstance(value, str):
        raise ValueError(f"{location}: expected string")
    return value


def integer(value: object, location: str) -> int:
    if not isinstance(value, int) or isinstance(value, bool):
        raise ValueError(f"{location}: expected integer")
    return value


def read_policies16(path: Path) -> Policies16:
    result: Policies16 = {}
    for module, raw in object_fields(json.loads(path.read_text()), str(path)).items():
        if module == "_notice":
            continue
        functions: dict[str, tuple[PointerPolicy, ...]] = {}
        for name, items in object_fields(raw, module).items():
            if not isinstance(items, list):
                raise ValueError(f"{module}.{name}: expected pointer policy list")
            policies: list[PointerPolicy] = []
            for item in cast(list[object], items):
                fields = object_fields(item, name)
                kind = string(fields.get("kind"), name)
                permissions = integer(fields.get("permissions"), name)
                nullable = fields.get("nullable")
                if kind not in {"string", "command", "environment", "live", "copy", "struct16"}:
                    raise ValueError(f"{name}: invalid pointer kind {kind!r}")
                if permissions not in range(8) or not isinstance(nullable, bool):
                    raise ValueError(f"{name}: invalid permissions or nullable flag")
                if kind == "struct16" and nullable:
                    raise ValueError(f"{name}: struct16 requires a non-null structure")
                policies.append(
                    PointerPolicy(
                        string(fields.get("name"), name),
                        string(fields.get("size"), name),
                        permissions,
                        kind,
                        nullable,
                    )
                )
            functions[name] = tuple(policies)
        result[module] = functions
    return result


def read_policies32(path: Path) -> Policies32:
    result: Policies32 = {}
    for module, raw in object_fields(json.loads(path.read_text()), str(path)).items():
        if module == "_notice":
            continue
        functions: dict[str, Abi32] = {}
        for name, item in object_fields(raw, module).items():
            fields = object_fields(item, name)
            size = integer(fields.get("argument_bytes"), name)
            pop = integer(fields.get("callee_pop"), name)
            convention = string(fields.get("convention"), name)
            if not 0 <= pop <= size <= ARGUMENT_BYTES_MAX or convention not in {
                "LX_ABI_STACK32",
                "LX_ABI_EAX32",
            }:
                raise ValueError(f"{name}: invalid wire ABI")
            if size % 4 or pop % 4 or (convention == "LX_ABI_EAX32" and (size != 4 or pop)):
                raise ValueError(f"{name}: invalid wire argument alignment or EAX convention")
            native_bridge = fields.get("native_bridge", False)
            if not isinstance(native_bridge, bool):
                raise ValueError(f"{name}: native_bridge must be Boolean")
            functions[name] = Abi32(size, pop, convention, native_bridge)
        result[module] = functions
    return result


@dataclass(frozen=True)
class Prototype:
    result: str
    name: str
    arguments: tuple[Argument, ...]
    use16: bool
    variadic: bool


@dataclass(frozen=True)
class Forwarder:
    """An export that resolves to another module's ordinal or entry name."""

    name: str
    ordinal: int
    module: str
    target_ordinal: int
    target_name: str


@dataclass(frozen=True)
class DefExport:
    name: str
    internal: str
    ordinal: int


@dataclass(frozen=True)
class Definition:
    library: str
    exports: tuple[DefExport, ...]

    @property
    def module(self) -> str:
        return self.library.lower()


def strip_comments(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", " ", text, flags=re.S)


def strip_preprocessor(text: str) -> str:
    """Remove directives, including backslash-continued macro bodies."""
    return re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", " ", text, flags=re.M)


def parse_prototype(line: str) -> Prototype:
    match = re.fullmatch(r"OS2EXPORT\s+(.+?)\s*\b(OS2API|OS2API16)\s+(\w+)\s*\((.*?)\)\s*;", line)
    if match is None:
        raise ValueError(f"could not parse export: {line}")
    result, api, name, parameters = (value.strip() for value in match.groups())
    arguments: list[Argument] = []
    variadic = False
    if parameters not in {"void", "VOID"}:
        parts = parameters.split(",")
        for index, parameter in enumerate(parts):
            if parameter.strip() == "...":
                if index != len(parts) - 1 or not index or api == "OS2API16":
                    raise ValueError(f"{name}: invalid variadic parameter list")
                variadic = True
                continue
            type_name, argument_name = parameter.strip().rsplit(None, 1)
            arguments.append(Argument(type_name, argument_name))
    return Prototype(result, name, tuple(arguments), api == "OS2API16", variadic)


def parse_prototypes(text: str) -> dict[str, str]:
    """Map each OS2EXPORT function name to its normalised declaration."""
    # Export prototypes may wrap across lines and contain parameter comments.
    text = strip_preprocessor(strip_comments(text))
    declarations: dict[str, str] = {}
    for declaration in re.split(r"(?<=;)", text):
        line = " ".join(declaration.split())
        start = line.find("OS2EXPORT")
        if start < 0:
            continue
        line = line[start:]
        match = re.search(r"\b(?:OS2API|OS2API16)\s+(\w+)\s*\(", line)
        if match is None or not line.endswith(";"):
            continue
        name = match.group(1)
        if declarations.get(name, line) != line:
            raise ValueError(f"{name}: conflicting export prototypes")
        declarations[name] = line
    return declarations


def parse_data_exports(text: str) -> dict[str, int]:
    """Read LX_GUEST_DATA_EXPORT(name, bytes) declarations."""
    exports: dict[str, int] = {}
    for name, size in re.findall(
        r"\bLX_GUEST_DATA_EXPORT\(\s*(\w+)\s*,\s*(\d+)\s*\)\s*;", strip_comments(text)
    ):
        if not int(size):
            raise ValueError(f"{name}: data export requires a nonzero size")
        exports[name] = int(size)
    return exports


def parse_definition(text: str, location: str = "<def>") -> Definition:
    """Read a LINK386 module definition: LIBRARY and EXPORTS with ordinals.

    An EXPORTS entry is `name [= internal] @ordinal`. An internal name of the
    form MODULE.ordinal or MODULE.entry declares a forwarder.
    """
    library = ""
    exports: list[DefExport] = []
    in_exports = False
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        where = f"{location}:{number}"
        keyword = line.split(None, 1)[0].upper()
        if keyword == "LIBRARY":
            words = line.split()
            if len(words) < 2 or library:
                raise ValueError(f"{where}: expected one LIBRARY name")
            library = words[1]
            in_exports = False
            continue
        if keyword == "DESCRIPTION":
            in_exports = False
            continue
        if keyword == "EXPORTS":
            in_exports = True
            line = line[len("EXPORTS") :].strip()
            if not line:
                continue
        if not in_exports:
            raise ValueError(f"{where}: unsupported statement {keyword!r}")
        match = re.fullmatch(r"([\w$]+)(?:\s*=\s*([\w$]+(?:\.[\w$]+)?))?\s+@\s*(\d+)", line)
        if match is None:
            raise ValueError(f"{where}: could not parse export {line!r}")
        name, internal, ordinal = match.groups()
        exports.append(DefExport(name, internal or name, int(ordinal)))
    if not library:
        raise ValueError(f"{location}: missing LIBRARY statement")
    seen: dict[int, str] = {}
    for export in exports:
        if not 0 < export.ordinal <= ORDINAL_MAX:
            raise ValueError(f"{location}: {export.name}: ordinal out of range")
        if export.ordinal in seen:
            raise ValueError(
                f"duplicate ordinal #{export.ordinal}: {export.name} and {seen[export.ordinal]}"
            )
        seen[export.ordinal] = export.name
    return Definition(library, tuple(sorted(exports, key=lambda item: item.ordinal)))


def bind_exports(
    definition: Definition, prototypes: dict[str, str], data_sizes: dict[str, int]
) -> tuple[list[Function], list[DataExport], list[Forwarder]]:
    """Resolve each EXPORTS entry to a C prototype, a data export or a forwarder."""
    functions: list[Function] = []
    data: list[DataExport] = []
    forwarders: list[Forwarder] = []
    for export in definition.exports:
        if "." in export.internal:
            module, target = export.internal.split(".", 1)
            if target.isdecimal():
                if not 0 < int(target) <= ORDINAL_MAX:
                    raise ValueError(f"{export.name}: forwarder ordinal out of range")
                forwarders.append(Forwarder(export.name, export.ordinal, module, int(target), ""))
            else:
                forwarders.append(Forwarder(export.name, export.ordinal, module, 0, target))
        elif export.internal in data_sizes:
            data.append(DataExport(export.internal, export.ordinal, data_sizes[export.internal]))
        elif export.internal in prototypes:
            prototype = parse_prototype(prototypes[export.internal])
            functions.append(
                Function(
                    prototype.result,
                    prototype.name,
                    prototype.arguments,
                    export.ordinal,
                    export.name if export.name != export.internal else None,
                    prototype.use16,
                    prototype.variadic,
                )
            )
        else:
            raise ValueError(f"{definition.library}: no prototype for {export.internal}")
    return functions, data, forwarders


def bridge16(function: Function, policy: tuple[PointerPolicy, ...] | None) -> str:
    name = function.name
    lines: list[str] = []
    if policy is None:
        lines.append("#if !TWOINE_PORTABLE_LOADER\n")
    lines.append(f"static uint32 bridge16to32_{name}(uint8 *args) {{\n")
    pointers: dict[str, str] = {}
    for argument in reversed(function.arguments):
        kind = "PTRARG" if argument.type.startswith("P") else "ARG"
        if kind == "PTRARG":
            pointers[argument.name] = argument.type
        lines.append(
            f"    LX_NATIVE_MODULE_16BIT_BRIDGE_{kind}({argument.type}, {argument.name});\n"
        )
    if policy is not None:
        listed = {entry.name for entry in policy}
        if listed != pointers.keys() or len(listed) != len(policy):
            raise ValueError(f"{name}: incomplete USE16 pointer policy")
    if policy:
        lines.append(f"    LxGuestArgument __abi_args[{len(policy)}] = {{0}};\n")
        lines.append(
            "    uint32 __abi_result = ERROR_INVALID_PARAMETER;\n    int __abi_copy = 0;\n"
        )
        for index, entry in enumerate(policy):
            nullable = int(entry.nullable)
            if entry.kind in {"string", "command", "environment"}:
                count = {"string": 1, "command": 2, "environment": 0}[entry.kind]
                call = f"lx_guest_argument_strings(GProcessState.execution, {entry.name}_guest, {count}, {entry.size}, {nullable}, &__abi_args[{index}])"
            elif entry.kind == "struct16":
                lines.append("    {\n        LxGuestArgument __abi_prefix = {0};\n")
                lines.append(
                    f"        if (!lx_guest_argument_far(GProcessState.execution, {entry.name}_guest, 2, 1, 0, 0, &__abi_prefix)) goto __abi_done;\n"
                )
                lines.append(
                    "        size_t __abi_size = lx_guest_load_u16(__abi_prefix.host);\n"
                    "        lx_guest_argument_finish(&__abi_prefix, 0);\n"
                    "        if (__abi_size < 2) __abi_size = 2;\n"
                    f"        if (__abi_size > ({entry.size})) __abi_size = ({entry.size});\n"
                    f"        if (!lx_guest_argument_far(GProcessState.execution, {entry.name}_guest, __abi_size, {entry.permissions}, 0, 0, &__abi_args[{index}])) goto __abi_done;\n"
                    "    }\n"
                    f"    {entry.name} = ({pointers[entry.name]}) __abi_args[{index}].host;\n"
                )
                continue
            else:
                live = int(entry.kind == "live")
                call = f"lx_guest_argument_far(GProcessState.execution, {entry.name}_guest, {entry.size}, {entry.permissions}, {live}, {nullable}, &__abi_args[{index}])"
            lines.append(f"    if (!{call}) goto __abi_done;\n")
            lines.append(f"    {entry.name} = ({pointers[entry.name]}) __abi_args[{index}].host;\n")
    returns = function.result not in {"void", "VOID"}
    prefix = ("__abi_result = " if policy else "return ") if returns else ""
    arguments = ", ".join(argument.name for argument in function.arguments)
    lines.append(f"    {prefix}{name}({arguments});\n")
    if policy:
        if not returns:
            lines.append("    __abi_result = 0;\n")
        lines.append("    __abi_copy = 1;\n__abi_done:\n")
        for index in range(len(policy)):
            lines.append(f"    lx_guest_argument_finish(&__abi_args[{index}], __abi_copy);\n")
        lines.append("    return __abi_result;\n")
    elif not returns:
        lines.append("    return 0;\n")
    lines.append("}\n")
    if policy is None:
        lines.append("#endif\n")
    return "".join(lines) + "\n"


@dataclass(frozen=True)
class Layout:
    """Include paths written into a generated table."""

    framework32: str = FRAMEWORK32_INCLUDE
    bindings: str = "bindings.h"


def render(
    module: str,
    functions: list[Function],
    api16: dict[str, tuple[PointerPolicy, ...]],
    api32: dict[str, Abi32],
    data: tuple[DataExport, ...] = (),
    forwarders: tuple[Forwarder, ...] = (),
    layout: Layout | None = None,
) -> str:
    layout = layout or Layout()
    ordinals = [item.ordinal for item in data]
    ordinals += [function.ordinal for function in functions]
    ordinals += [item.ordinal for item in forwarders]
    collisions = {ordinal for ordinal in ordinals if ordinals.count(ordinal) > 1}
    if collisions:
        raise ValueError(f"{module}: export ordinals collide: {sorted(collisions)}")
    lines = [
        "/* 2ine. Zlib-style license; see LICENSE.txt. */\n"
        "/* Generated by lxapigen.py. */\n\n#if LX_LEGACY\n\n"
    ]
    forced = any(abi.native_bridge for abi in api32.values())
    support_guard = "" if forced else "#if TWOINE_PORTABLE_LOADER\n"
    support_end = "" if forced else "#endif\n"
    deinit = (
        "LX_NATIVE_MODULE_DEINIT_BRIDGED_SUPPORT"
        if forced
        else "LX_NATIVE_MODULE_DEINIT_32BIT_SUPPORT"
    )
    if api32:
        lines.append(f'#include "{layout.framework32}"\n' + support_guard)
        lines.append(f'#include "{layout.bindings}"\nLX_NATIVE_MODULE_32BIT_SUPPORT()\n')
        for name in sorted(api32):
            if forced and not api32[name].native_bridge:
                lines.append("#if TWOINE_PORTABLE_LOADER\n")
            lines.append(f"LX_NATIVE_MODULE_32BIT_API({name})\n")
            if forced and not api32[name].native_bridge:
                lines.append("#endif\n")
        lines.append(support_end + "\n")
    if data:
        if not api32:
            lines.append(f'#include "{layout.framework32}"\n')
        lines.append("LX_NATIVE_MODULE_DATA_SUPPORT()\n")
        for item in data:
            lines.append(f"LX_NATIVE_MODULE_DATA({item.name})\n")
        lines.append("\n")
    data_deinit = "    LX_NATIVE_MODULE_DEINIT_DATA_SUPPORT();\n" if data else ""
    use16 = [function for function in functions if function.use16]
    for function in use16:
        lines.append(bridge16(function, api16.get(function.name)))
    if use16:
        lines.append("LX_NATIVE_MODULE_16BIT_SUPPORT()\n")
        for function in use16:
            if function.name not in api16:
                lines.append("#if !TWOINE_PORTABLE_LOADER\n")
            lines.append(f"    LX_NATIVE_MODULE_16BIT_API({function.name})\n")
            if function.name not in api16:
                lines.append("#endif\n")
        lines.append(
            "LX_NATIVE_MODULE_16BIT_SUPPORT_END()\n\nLX_NATIVE_MODULE_DEINIT({\n    LX_NATIVE_MODULE_DEINIT_16BIT_SUPPORT();\n"
        )
        if api32:
            lines.append(f"    {deinit}();\n")
        lines.append(data_deinit)
        lines.append(
            f"}})\n\nstatic int init16_{module}(void) {{\n    LX_NATIVE_MODULE_INIT_16BIT_SUPPORT()\n"
        )
        for function in use16:
            size = sum(argument.size for argument in function.arguments)
            if function.name not in api16:
                lines.append("#if !TWOINE_PORTABLE_LOADER\n")
            lines.append(f"        LX_NATIVE_INIT_16BIT_BRIDGE({function.name}, {size})\n")
            if function.name not in api16:
                lines.append("#endif\n")
        lines.append("    LX_NATIVE_MODULE_INIT_16BIT_SUPPORT_END()\n    return 1;\n}\n\n")
    if api32:
        if not use16 and data:
            lines.append(f"LX_NATIVE_MODULE_DEINIT({{\n    {deinit}();\n{data_deinit}}})\n")
        elif not use16:
            lines.append(f"LX_NATIVE_MODULE_DEINIT({{ {deinit}(); }})\n")
        lines.append(
            f"{support_guard}static int init32_{module}(void) {{\n    LX_NATIVE_MODULE_INIT_32BIT_SUPPORT()\n"
        )
        for name, abi in sorted(api32.items()):
            if forced and not abi.native_bridge:
                lines.append("#if TWOINE_PORTABLE_LOADER\n")
            lines.append(
                f"    LX_NATIVE_INIT_32BIT_BRIDGE({name}, {abi.argument_bytes}, {abi.callee_pop}, {abi.convention})\n"
            )
            if forced and not abi.native_bridge:
                lines.append("#endif\n")
        lines.append(
            "    LX_NATIVE_MODULE_INIT_32BIT_SUPPORT_END()\n    return 1;\n}\n" + support_end
        )
    if data and not api32 and not use16:
        lines.append(f"LX_NATIVE_MODULE_DEINIT({{\n{data_deinit}}})\n")
    if data:
        total = sum(data_slot(item.size) for item in data)
        lines.append(
            f"static int initdata_{module}(void) {{\n"
            f"    LX_NATIVE_MODULE_INIT_DATA_SUPPORT({total})\n"
        )
        offset = 0
        for item in data:
            lines.append(f"    LX_NATIVE_INIT_DATA({item.name}, {offset})\n")
            offset += data_slot(item.size)
        lines.append("    return 1;\n}\n")
    for item in forwarders:
        lines.append(
            f'LX_NATIVE_FORWARDER(lx_forward_{item.ordinal}, "{item.module}", '
            f'{item.target_ordinal}, "{item.target_name}");\n'
        )
    lines.append("LX_NATIVE_MODULE_INIT({\n")
    if data:
        lines.append(f"    if (!initdata_{module}()) return 0;\n")
    if use16:
        lines.append(f"    if (!init16_{module}()) return 0;\n")
    if api32:
        if forced:
            lines.append(f"    if (!init32_{module}()) return 0;\n")
        else:
            lines.append(f"    LX_NATIVE_INIT_32BIT_MODULE({module})\n")
    lines.append("})\n")
    pending: list[tuple[int, str]] = [
        (item.ordinal, f"    LX_NATIVE_EXPORT_DATA({item.name}, {item.ordinal}),\n")
        for item in data
    ]
    pending += [
        (
            item.ordinal,
            f'    LX_NATIVE_EXPORT_FORWARDER(lx_forward_{item.ordinal}, "{item.name}", '
            f"{item.ordinal}),\n",
        )
        for item in forwarders
    ]
    pending.sort()
    for function in functions:
        while pending and pending[0][0] < function.ordinal:
            lines.append(pending.pop(0)[1])
        name = function.name
        suffix = "16" if function.use16 else "32" if name in api32 else ""
        hidden = name not in (api16 if function.use16 else api32)
        if hidden:
            lines.append("#if !TWOINE_PORTABLE_LOADER\n")
        macro = f"LX_NATIVE_EXPORT{suffix}"
        if not function.use16 and name in api32 and api32[name].native_bridge:
            macro = "LX_NATIVE_EXPORT32_BRIDGED"
        arguments = f"{name}, {function.ordinal}"
        if function.exported_name is not None:
            macro += "_DIFFERENT_NAME"
            arguments = f'{name}, "{function.exported_name}", {function.ordinal}'
        lines.append(f"    {macro}({arguments}),\n")
        if hidden:
            lines.append("#endif\n")
    for _, line in pending:
        lines.append(line)
    lines.append(
        f"\nLX_NATIVE_MODULE_INIT_END()\n\n#endif /* LX_LEGACY */\n\n/* end of {module}-lx.h ... */\n\n"
    )
    return "".join(lines).rstrip() + "\n"


def bindings_include(root: Path, definition: Path) -> str:
    return (definition.parent / BINDINGS).relative_to(root).as_posix()


def read_headers(root: Path) -> tuple[dict[str, str], dict[str, int]]:
    """Collect export prototypes and data-export sizes from the API headers."""
    prototypes: dict[str, str] = {}
    data: dict[str, int] = {}
    for pattern in HEADER_GLOBS:
        for header in sorted(root.glob(pattern)):
            if (
                header.name in FRAMEWORK_HEADERS
                or header.name.startswith("bindings")
                or "generated" in header.parts
            ):
                continue
            text = header.read_text()
            for name, declaration in parse_prototypes(text).items():
                if prototypes.get(name, declaration) != declaration:
                    raise ValueError(f"{name}: conflicting export prototypes ({header.name})")
                prototypes[name] = declaration
            data.update(parse_data_exports(text))
    return prototypes, data


def generate(root: Path, *, check: bool = False) -> bool:
    policies16 = read_policies16(root / POLICIES16)
    policies32 = read_policies32(root / POLICIES32)
    prototypes, data_sizes = read_headers(root)
    outputs: dict[Path, str] = {}
    for pattern in DEFINITION_GLOBS:
        for path in sorted(root.glob(pattern)):
            definition = parse_definition(path.read_text(), path.name)
            module = definition.module
            functions, data, forwarders = bind_exports(definition, prototypes, data_sizes)
            layout = Layout(bindings=bindings_include(root, path))
            outputs[path.parent / "generated" / f"{module}-lx.h"] = render(
                module,
                functions,
                policies16.get(module, {}),
                policies32.get(module, {}),
                tuple(data),
                tuple(forwarders),
                layout,
            )
    changed = False
    for path, text in outputs.items():
        if path.exists() and path.read_text() == text:
            continue
        changed = True
        print(f"{path.name}: {'out of date' if check else 'updated'}")
        if not check:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
    return changed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check", action="store_true", help="report stale glue without changing files"
    )
    check = bool(parser.parse_args().check)
    try:
        changed = generate(Path(__file__).resolve().parents[2], check=check)
    except (OSError, ValueError, KeyError) as error:
        print(f"lxapigen: {error}", file=sys.stderr)
        return 1
    return int(check and changed)


if __name__ == "__main__":
    raise SystemExit(main())
