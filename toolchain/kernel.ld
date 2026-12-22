/*
 * Copyright (C) 2026 Sebastiano-Florin Bonta
 *
 * This file is part of BontaOS.
 *
 * BontaOS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BontaOS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with BontaOS.  If not, see <https://www.gnu.org/licenses/>.
 */

ENTRY(KernelEntry)

PHDRS
{
    text PT_LOAD FLAGS(5); /* read, execute */
    read_only_data PT_LOAD FLAGS(4); /* read */
    relocated_read_only_data PT_LOAD FLAGS(6); /* read, write until relocated, then read */
    data PT_LOAD FLAGS(6); /* read, write */
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS
{
    . = 0;
    KernelImageStart = .;

    KernelImageTextStart = .;
    .text : { *(.text .text.*) } :text
    .plt : { *(.plt .plt.*) } :text
    . = ALIGN(4096);
    KernelImageTextEnd = .;

    KernelImageReadOnlyDataStart = .;
    .note.gnu.build-id : { *(.note.gnu.build-id) } :read_only_data
    .rodata : { *(.rodata .rodata.*) } :read_only_data
    .eh_frame_hdr : { *(.eh_frame_hdr) } :read_only_data
    .eh_frame : { KEEP(*(.eh_frame)) } :read_only_data
    .sframe : { *(.sframe) } :read_only_data
    .dynsym : { *(.dynsym) } :read_only_data
    .gnu.hash : { *(.gnu.hash) } :read_only_data
    .hash : { *(.hash) } :read_only_data
    .dynstr : { *(.dynstr) } :read_only_data
    .gnu.version : { *(.gnu.version) } :read_only_data
    .gnu.version_d : { *(.gnu.version_d) } :read_only_data
    .gnu.version_r : { *(.gnu.version_r) } :read_only_data
    .rela.dyn : { *(.rela.*) } :read_only_data
    KernelImageRelocationsStart = ADDR(.rela.dyn);
    KernelImageRelocationsEnd = ADDR(.rela.dyn) + SIZEOF(.rela.dyn);
    . = ALIGN(4096);
    KernelImageReadOnlyDataEnd = .;

    KernelImageRelocatedReadOnlyDataStart = .;
    .data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) } :relocated_read_only_data
    .dynamic : { *(.dynamic) } :relocated_read_only_data :dynamic
    .got : { *(.got .got.plt) } :relocated_read_only_data
    . = ALIGN(4096);
    KernelImageRelocatedReadOnlyDataEnd = .;

    KernelImageDataStart = .;
    .data : { *(.data .data.*) } :data
    .bss : { *(.dynbss) *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(4096);
    KernelImageDataEnd = .;

    KernelImageEnd = .;

    .symtab 0 : { *(.symtab) }
    .strtab 0 : { *(.strtab) }
    .shstrtab 0 : { *(.shstrtab) }

    /DISCARD/ : { *(.comment) *(.note .note.*) *(.interp) }
}
