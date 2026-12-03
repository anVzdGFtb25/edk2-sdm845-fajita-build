#!/usr/bin/env python3
"""Generate sdm845Pkg/Include/FajitaPlatformConfig.h from uefiplat-fajita.cfg.

Our sdm845 UEFI build has no uefiplat.cfg parser: Qualcomm's UefiPlatCfg.c /
UefiCfgLib / ParserLib are not part of it, and the cfg file is not embedded in
any FV.  The cfg under Tools/ is therefore a data source only; this script
turns the handful of values the firmware actually uses into C macros so they
stop being hand-written magic numbers scattered over the tree.

Run from the repository root (or from anywhere, paths are resolved against the
script location):

    python sdm845Pkg/Tools/gen_fajita_platform_config.py

The output is committed, so a plain "git diff" shows when the cfg and the
firmware constants drift apart.
"""

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CFG = HERE / "uefiplat-fajita.cfg"
OUT = HERE.parent / "Include" / "FajitaPlatformConfig.h"

# [ConfigParameters] key -> macro name
CONFIG_MACROS = [
    ("PSHoldOffset", "FAJITA_PSHOLD_OFFSET"),
    ("PSHoldSHFT", "FAJITA_PSHOLD_SHIFT"),
    ("DloadCookieAddr", "FAJITA_DLOAD_COOKIE_ADDR"),
    ("DloadCookieValue", "FAJITA_DLOAD_COOKIE_VALUE"),
    ("EDLCookieAddr", "FAJITA_EDL_COOKIE_ADDR"),
    ("SharedIMEMBaseAddr", "FAJITA_SHARED_IMEM_BASE"),
]

# [RegisterMap] label -> (base macro, size macro)
REGION_MACROS = [
    ("PSHOLD", "FAJITA_PSHOLD_ADDRESS", "FAJITA_PSHOLD_SIZE"),
    ("IMEM Cookie Base", "FAJITA_IMEM_COOKIE_ADDRESS", "FAJITA_IMEM_COOKIE_SIZE"),
]


def parse_config(text):
    """key = value pairs in [ConfigParameters] (values are ints or strings)."""
    values = {}
    section = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        if section != "ConfigParameters" or "=" not in line:
            continue
        key, _, value = line.partition("=")
        values[key.strip()] = value.strip().strip('"')
    return values


def parse_regions(text):
    """0xBASE, 0xSIZE, "LABEL", ... entries in [RegisterMap]."""
    regions = {}
    section = None
    pat = re.compile(
        r'^\s*(0x[0-9A-Fa-f]+)\s*,\s*(0x[0-9A-Fa-f]+)\s*,\s*"([^"]+)"'
    )
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        if section != "RegisterMap":
            continue
        m = pat.match(line)
        if m:
            regions[m.group(3)] = (int(m.group(1), 0), int(m.group(2), 0))
    return regions


def to_int(value, key):
    try:
        return int(value, 0)
    except ValueError:
        sys.exit(f"{CFG.name}: {key} = {value!r} is not a number")


def main():
    text = CFG.read_text(encoding="utf-8")
    config = parse_config(text)
    regions = parse_regions(text)

    lines = [
        "/** @file FajitaPlatformConfig.h",
        "",
        "  fajita (OnePlus 6T) platform constants, generated from",
        "  sdm845Pkg/Tools/uefiplat-fajita.cfg.",
        "",
        "  DO NOT EDIT: run sdm845Pkg/Tools/gen_fajita_platform_config.py instead.",
        "",
        "  The cfg itself is NOT parsed by this firmware and is not embedded in the",
        "  FD; Qualcomm's UefiPlatCfg.c / UefiCfgLib / ParserLib are not part of this",
        "  build.  These macros are the only way its values reach the firmware, and",
        "  they are what the UefiCfgLib / HWIO shims answer with.",
        "",
        "  Copyright (c) 2026, OpenCode. All rights reserved.",
        "  SPDX-License-Identifier: BSD-2-Clause-Patent",
        "**/",
        "",
        "#ifndef FAJITA_PLATFORM_CONFIG_H_",
        "#define FAJITA_PLATFORM_CONFIG_H_",
        "",
    ]

    for key, macro in CONFIG_MACROS:
        if key not in config:
            sys.exit(f"{CFG.name}: missing [ConfigParameters] {key}")
        value = to_int(config[key], key)
        lines.append(f"#define {macro:<26} 0x{value:08X}U   /* {key} */")

    lines.append("")
    for label, macro, size_macro in REGION_MACROS:
        if label not in regions:
            sys.exit(f"{CFG.name}: missing [RegisterMap] region {label}")
        base, size = regions[label]
        lines.append(f"#define {macro:<26} 0x{base:08X}U   /* {label} */")
        lines.append(f"#define {size_macro:<26} 0x{size:08X}U   /* {label} */")

    lines += [
        "",
        "#endif /* FAJITA_PLATFORM_CONFIG_H_ */",
        "",
    ]

    OUT.write_text("\n".join(lines), encoding="ascii", newline="\n")
    print(f"wrote {OUT} ({len(lines)} lines)")


if __name__ == "__main__":
    main()
