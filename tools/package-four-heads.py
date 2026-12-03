#!/usr/bin/env python3
"""Build the preserving Four Heads image from a linked runtime and upstream v4."""
import argparse
import hashlib
import struct
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[1]
DONOR_SHA = "e73e3786c1a2b33cf92685f92533404f5eec78f4f9384607725bf7c2140badbf"
BASE, END, DISPATCH = 0x20000, 0x7c000, 0x7f000
JOURNAL = 0x7a000
RAM, RAM_END = 0x20000000, 0x20040000


def require(condition, message):
    if not condition:
        raise ValueError(message)


def package(elf_path, donor, prefix):
    require(hashlib.sha256(donor).hexdigest() == DONOR_SHA, "Expected the upstream preserving v4 image")
    image = bytearray(donor)
    image[:END-BASE] = b'\xff' * (END-BASE)
    with elf_path.open('rb') as stream:
        elf = ELFFile(stream)
        require(elf['e_machine'] == 'EM_ARM' and elf.little_endian, "Expected a little-endian ARM executable")
        symbols = elf.get_section_by_name('.symtab')
        require(symbols and symbols.get_symbol_by_name('fh_render'), "Expected a Four Heads runtime")
        for segment in elf.iter_segments():
            if segment['p_type'] != 'PT_LOAD':
                continue
            flash, size = segment['p_paddr'], segment['p_filesz']
            run, memory = segment['p_vaddr'], segment['p_memsz']
            require((BASE <= run and run+memory <= JOURNAL) or
                    (RAM <= run and run+memory <= RAM_END), "Runtime exceeds its flash or RAM region")
            if size:
                require(BASE <= flash and flash+size <= JOURNAL, "Load segment overlaps a reserved page")
                image[flash-BASE:flash-BASE+size] = segment.data()
    stack, reset = struct.unpack_from('<II', image)
    require(RAM <= stack <= RAM_END and stack % 8 == 0 and
            BASE < reset < JOURNAL and reset & 1, "Invalid runtime vectors")
    with TemporaryDirectory() as tmp:
        obj, linked, raw = [Path(tmp)/name for name in ('dispatch.o','dispatch.elf','dispatch.bin')]
        subprocess.run([prefix+'as','-mcpu=cortex-m4','-mthumb','--defsym',f'NORMAL_RESET={reset}',
                        ROOT/'tools/startup612/dispatch.S','-o',obj],check=True)
        subprocess.run([prefix+'ld','-Ttext=0x7f000','-e','dispatch',obj,'-o',linked],check=True)
        subprocess.run([prefix+'objcopy','-O','binary',linked,raw],check=True)
        data = raw.read_bytes()
    require(0 < len(data) <= 4096, "Invalid dispatcher size")
    image[DISPATCH-BASE:DISPATCH-BASE+4096] = data.ljust(4096,b'\xff')
    struct.pack_into('<I',image,4,DISPATCH|1)
    require(image[END-BASE:DISPATCH-BASE] == donor[END-BASE:DISPATCH-BASE] and
            image[DISPATCH-BASE+4096:] == donor[DISPATCH-BASE+4096:], "Preserved region changed")
    return image


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime',required=True,type=Path)
    parser.add_argument('--donor',type=Path,default=ROOT/'sp1_looper.bin')
    parser.add_argument('--toolchain-prefix',required=True)
    parser.add_argument('--output',required=True,type=Path)
    opts = parser.parse_args()
    result = package(opts.runtime,opts.donor.read_bytes(),opts.toolchain_prefix)
    with opts.output.open('xb') as out:
        out.write(result)
    print(hashlib.sha256(result).hexdigest(), opts.output)
