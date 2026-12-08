# SPDX-License-Identifier: GPL-3.0-or-later
"""Per-game configuration of Xenoblade Chronicles: Definitive Edition - Nintendo Switch 2 Edition.

Source: the ExeFS of program 0400FF500E34A001 (package version 2.0.0 of the user's own .nup), NSO headers only.
Module list and build ids are read from the dump; the loader bases are the Switch 2 loader's and were confirmed by the
boot trace. The package also holds program 0400FF500E34A000 (5 modules, a different sdk): it is not what this config lifts.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
from nxrecomp.config import GameConfig, ModuleSpec          # noqa: E402


class Config(GameConfig):
    name = 'xc1dens2'
    # Application id inferred from the add-on 0100FF500E34B001 in the same package; the lifted program is 0400FF500E34A001.
    title_id = '0100FF500E34A000'
    version = 'NS2 Edition 2.0.0'
    build_id = 'BB7B2F62784F5FAA1282AA5F5C61EF168763DCD7'      # main
    build_ids = {
        'main': 'BB7B2F62784F5FAA1282AA5F5C61EF168763DCD7',
        'sdk': '41D4DE4A3B78214AD20C896960DF0E5EA0ED595F',
        'subsdk0': '593524E167FECD3C7A42A184C9DA3963B207F7C4',
        'subsdk1': 'E07DB55579B1943E3CD867967ED9A05A309BF2CD',
        'subsdk2': '9A28F421C8E4E9FDA325FDCD963C93F9AA05E12B',
        'subsdk3': '07E685D1C23A77A389FD205288AE904C34E059A0',
        'rtld': 'D7A368B573CE3DEF3C8EF1ADEBE16D91DC45608F',
    }
    modules = [
        ModuleSpec('main', 0x7100000000, 'main'),
        ModuleSpec('sdk', 0x7500000000, 'sdk'),
        ModuleSpec('subsdk0', 0x7600000000, 'subsdk0'),
        ModuleSpec('rtld', 0x7700000000, 'rtld'),
        ModuleSpec('subsdk1', 0x7640000000, 'subsdk1'),
        ModuleSpec('subsdk2', 0x7680000000, 'subsdk2'),
        ModuleSpec('subsdk3', 0x76C0000000, 'subsdk3'),
    ]
    overrides = {}
    # rtld entry points: 0x0 process entry, 0x1470 PLT0 stub.
    extra_entries = {'rtld': [0x0, 0x1470]}
    # sdk: the hand-written SIMD kernels of the image decoder (no FDE, no symbol, never the target of a bl) are reached only
    # through a table of code pointers; without an entry each call dies with "indirect call to an address that is not a known
    # function" (seen 455 s into the opening of Xenoblade Chronicles 3 at 0x5bf50; the sdk is the same module here).
    code_entries = {'sdk': [0x5bf50, 0x5c1b8, 0x5c420, 0x5c688, 0x5c8f0, 0x5cb58, 0x5d034, 0x5d354,
                            0x5d674, 0x5d938, 0x5dbfc, 0x5dec0, 0x5e184, 0x5e448, 0x5e70c, 0x5ea88]}
    patches = None
