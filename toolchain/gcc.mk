# Copyright (C) 2026 Sebastiano-Florin Bonta
#
# This file is part of BontaOS.
#
# BontaOS is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# BontaOS is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with BontaOS.  If not, see <https://www.gnu.org/licenses/>.

CC = gcc

CFLAGS = \
	-std=c17 \
	-fPIE \
	-MMD \
	-MP \
	-Wall \
	-Wextra \
	-Wpedantic \
	-ffreestanding \
	-mno-red-zone \
	-mgeneral-regs-only \
	-mdirect-extern-access \
	-fno-stack-protector \
	-fcf-protection=none

LD = ld

LDFLAGS = \
	-static \
	-pie \
	--no-dynamic-linker \
	-z text \
	--hash-style=gnu \
	--build-id \
	--eh-frame-hdr \
	-T toolchain/kernel.ld \
	--orphan-handling=error
