#!/usr/bin/env python3

import argparse
import os
import sys
import shutil
import struct
import subprocess
import tempfile
import select
import time

architecture = os.environ.get("ARCH", "x86_64")
firmware_mode = os.environ.get("FIRMWARE", "BIOS").upper()
IMAGE_NAME = f"WindogeOS-{architecture}"

BIN_DIR = os.path.abspath("binaries")
LIMINE = os.path.join(BIN_DIR, "limine")
OVMF = os.path.join(BIN_DIR, f"ovmf-code-{architecture}.fd")

LIMINE_BIOS_SYS = os.path.join(BIN_DIR, "limine-bios.sys")
LIMINE_BIOS_CD = os.path.join(BIN_DIR, "limine-bios-cd.bin")
LIMINE_UEFI_CD = os.path.join(BIN_DIR, "limine-uefi-cd.bin")

hdd_size_mib = 6
BOOT_PARTITION_SIZE_MIB = 1
PACKAGED_PROGRAMS = ("vi", "spreadsheet", "archive")

USB_STICK_IMG = os.path.abspath(f"usb.img")

qemu_config = {
    "memory": "24M",
    "machine": [],
    "cpu": [],
    "drive": [
        "-drive", f"file={USB_STICK_IMG},if=none,id=usbstick,format=raw"
    ],
    "devices": [
        "-device", "qemu-xhci,id=xhci",
        "-device", "usb-kbd,bus=xhci.0",
        "-device", "usb-storage,bus=xhci.0,drive=usbstick"
    ],
    "firmware": []
}

boot_image_config = {
    "name": IMAGE_NAME,
    "efi_binary": None,
    "sgdisk_mbr_flags": []
}


def run_command(cmd, env=None, cwd=None):
    try:
        result = subprocess.run(
            cmd,
            cwd=cwd,
            env=env,
            text=True,
            capture_output=True,
            check=True
        )
        if result.stdout.strip():
            print(result.stdout)
        if result.stderr.strip():
            print(result.stderr)
        return result
    except subprocess.CalledProcessError as e:
        print("\n================================================")
        print("BUILD FAILED")
        print("================================================")
        if e.stdout:
            print("\n--- STDOUT ---")
            print(e.stdout)
        if e.stderr:
            print("\n--- STDERR ---")
            print(e.stderr)
        print(f"\nExit code: {e.returncode}")
        sys.exit(e.returncode)


if architecture == "x86_64":
    if firmware_mode == "UEFI":
        qemu_config["machine"] = ["-M", "q35"]
        qemu_config["firmware"] = [
            "-drive",
            f"if=pflash,unit=0,format=raw,file={OVMF},readonly=on"
        ]
    elif firmware_mode == "BIOS":
        qemu_config["machine"] = ["-M", "pc"]
        boot_image_config["sgdisk_mbr_flags"] = ["-m", "1"]
    else:
        sys.exit(f"Error: Unsupported firmware mode '{firmware_mode}'.")

    qemu_config["devices"] = ["-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0"]
    boot_image_config["efi_binary"] = "BOOTX64.EFI"
else:
    if firmware_mode == "BIOS":
        sys.exit(f"Error: BIOS boot is not supported on target architecture {architecture}.")
    if firmware_mode != "UEFI":
        sys.exit(f"Error: Unsupported firmware mode '{firmware_mode}'.")

    qemu_config["machine"] = ["-M", "virt"]
    qemu_config["devices"] = ["-device", "ramfb", "-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0"]
    qemu_config["firmware"] = ["-drive", f"if=pflash,unit=0,format=raw,file={OVMF},readonly=on"]

    if architecture == "aarch64":
        qemu_config["cpu"] = ["-cpu", "cortex-a72"]
        boot_image_config["efi_binary"] = "BOOTAA64.EFI"
    elif architecture == "riscv64":
        qemu_config["cpu"] = ["-cpu", "rv64"]
        boot_image_config["efi_binary"] = "BOOTRISCV64.EFI"
    elif architecture == "loongarch64":
        qemu_config["cpu"] = ["-cpu", "la464"]
        boot_image_config["efi_binary"] = "BOOTLOONGARCH64.EFI"
    else:
        sys.exit(f"Error: Unsupported architecture '{architecture}'.")


def verify_build_dependencies():
    required = [LIMINE, LIMINE_UEFI_CD]

    if architecture == "x86_64":
        required += [LIMINE_BIOS_SYS, LIMINE_BIOS_CD]

    if firmware_mode == "UEFI":
        required.append(OVMF)

    missing = [f for f in required if not os.path.isfile(f)]

    if missing:
        print("\nMissing binaries:\n")
        for f in missing:
            print(f"  {f}")
        sys.exit(1)


def find_clang():
    for name in ["clang", "clang-18", "clang-17", "clang-16", "clang-15", "clang-14", "clang-13", "clang-12"]:
        path = shutil.which(name)
        if path:
            return path
    return "clang"


def clean_build_artifacts():
    removed = []

    def remove_if_untracked(path):
        if not os.path.lexists(path):
            return
        result = subprocess.run(
            ["git", "ls-files", "--", path],
            text=True,
            capture_output=True,
            check=True,
        )
        if result.stdout.strip():
            print(f"[CLEAN] Preserving tracked path: {path}")
            return
        if os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path)
        else:
            os.remove(path)
        removed.append(path)

    for path in (
        "kernel.elf",
        f"{boot_image_config['name']}.img",
    ):
        remove_if_untracked(path)

    for root in ("kernel", "programs"):
        remove_if_untracked(os.path.join(root, f"bin-{architecture}"))

    remove_if_untracked("__pycache__")

    if removed:
        print("[CLEAN] Removed:")
        for path in removed:
            print(f"  {path}")
    else:
        print("[CLEAN] No generated build artifacts found")


def compile_kernel_binary():
    verify_build_dependencies()
    env = os.environ.copy()

    clang_path = find_clang()
    clangxx_path = shutil.which("clang++") or "clang++"
    lld_path = shutil.which("ld.lld") or "ld.lld"
    nasm_path = shutil.which("nasm") or "nasm"

    if architecture == "x86_64":
        linker_script = os.path.abspath("linkers/x86_64.ld")
    elif architecture == "aarch64":
        linker_script = os.path.abspath("linkers/arm64.ld")
    else:
        linker_script = os.path.abspath(f"linkers/{architecture}.ld")

    if not os.path.isfile(linker_script):
        print(f"Error: Linker script not found at {linker_script}")
        sys.exit(1)

    obj_dir = os.path.abspath(f"kernel/bin-{architecture}")
    replace_build_directory(obj_dir)
    kernel_output = os.path.abspath("kernel.elf")

    kernel_src_dir = os.path.abspath("kernel")
    source_files = []
    if os.path.exists(kernel_src_dir):
        for root, dirs, files in os.walk(kernel_src_dir):
            if "bin-" in root:
                continue
            for file in files:
                if file.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                    source_files.append(os.path.join(root, file))

    if not source_files:
        print("Error: No kernel source files found in 'kernel/' directory!")
        sys.exit(1)

    target_triples = {
        "x86_64": "x86_64-elf",
        "aarch64": "aarch64-elf",
        "riscv64": "riscv64-elf",
        "loongarch64": "loongarch64-elf"
    }
    target_triple = target_triples.get(architecture, f"{architecture}-elf")

    object_files = []
    print(f"[BUILD] Compiling kernel for target triple '{target_triple}'...")

    for src in source_files:
        rel_path = os.path.relpath(src, kernel_src_dir)
        obj_name = os.path.splitext(rel_path)[0] + ".o"
        obj_path = os.path.join(obj_dir, obj_name)
        os.makedirs(os.path.dirname(obj_path), exist_ok=True)

        if src.endswith(".asm") and architecture == "x86_64":
            compile_cmd = [
                nasm_path,
                "-felf64",
                src,
                "-o", obj_path
            ]
        elif src.endswith((".asm", ".s", ".S")) and architecture != "x86_64":
            compile_cmd = [
                clang_path,
                f"--target={target_triple}",
                "-c", src,
                "-o", obj_path
            ]
        elif src.endswith((".cpp", ".cc")):
            compile_cmd = [
                clangxx_path,
                f"--target={target_triple}",
                "-Ikernel/headers",
                "-ffreestanding",
                "-fno-pie",
                "-mcmodel=kernel",
                "-mno-sse",
                "-mno-mmx",
                "-mno-sse2",
                "-mno-avx",
                "-fno-stack-protector",
                "-c", src,
                "-o", obj_path
            ]
            if architecture == "x86_64":
                compile_cmd.extend(["-mno-red-zone", "-m64"])
        else:
            compile_cmd = [
                clang_path,
                f"--target={target_triple}",
                "-Ikernel/headers",
                "-ffreestanding",
                "-fno-pie",
                "-mcmodel=kernel",
                "-fno-stack-protector",
                "-mno-sse",
                "-mno-mmx",
                "-mno-sse2",
                "-mno-avx",
                "-c", src,
                "-o", obj_path
            ]
            if architecture == "x86_64":
                compile_cmd.extend(["-mno-red-zone", "-m64"])

        run_command(compile_cmd, env=env)
        object_files.append(obj_path)

    print(f"[LINK] Linking kernel binary to {kernel_output} using {lld_path}...")
    link_cmd = [
        lld_path,
        "-nostdlib",
        "-static",
        "-T", linker_script,
        "-o", kernel_output
    ] + object_files

    run_command(link_cmd, env=env)
    print(f"[SUCCESS] Kernel compiled successfully at {kernel_output}")
    return obj_dir


def inspect_and_stamp_elf(elf_path):
    with open(elf_path, "r+b") as f:
        header = f.read(64)
        if len(header) < 64 or header[:4] != b"\x7fELF":
            raise RuntimeError(f"Output file is not a valid ELF binary: {elf_path}")

        ei_class = header[4]
        ei_data = header[5]
        endian = "<" if ei_data == 1 else ">"

        if ei_class == 2:
            e_type, e_machine, _, e_entry, e_phoff = struct.unpack_from(endian + "HHIQQ", header, 16)
            e_phentsize, e_phnum = struct.unpack_from(endian + "HH", header, 54)
        else:
            e_type, e_machine = struct.unpack_from(endian + "HH", header, 16)
            e_entry = 0
            e_phoff = 0
            e_phentsize = 0
            e_phnum = 0

        f.seek(7)
        f.write(b"\x44")

        print(
            f"  [ELF] {os.path.basename(elf_path)}: "
            f"type={e_type} mach={e_machine} entry=0x{e_entry:x} "
            f"phoff=0x{e_phoff:x} phnum={e_phnum} phentsize={e_phentsize}"
        )

        if ei_class == 2 and e_phoff > 0 and e_phentsize >= 56 and e_phnum > 0:
            f.seek(e_phoff)
            ph_table = f.read(e_phnum * e_phentsize)
            for idx in range(e_phnum):
                entry = ph_table[idx * e_phentsize:(idx + 1) * e_phentsize]
                if len(entry) < 56:
                    break
                p_type, p_flags, p_offset, p_vaddr, _, p_filesz, p_memsz = struct.unpack_from(
                    endian + "IIQQQQQ", entry, 0
                )
                if p_type == 1:
                    print(
                        f"    PT_LOAD[{idx}] flags=0x{p_flags:x} off=0x{p_offset:x} "
                        f"vaddr=0x{p_vaddr:x} filesz=0x{p_filesz:x} memsz=0x{p_memsz:x}"
                    )


def compile_userland_programs():
    programs_dir = os.path.abspath("programs")
    if not os.path.exists(programs_dir):
        print("[Build Info] 'programs/' directory not found. Skipping userland compilation.")
        return [], []

    linker_script = os.path.abspath("linkers/apps_elf.ld")
    if not os.path.isfile(linker_script):
        print(f"Error: Userland linker script not found at {linker_script}")
        sys.exit(1)

    clang_path = find_clang()
    clangxx_path = shutil.which("clang++") or "clang++"
    nasm_path = shutil.which("nasm") or "nasm"
    lld_path = shutil.which("ld.lld") or "ld.lld"

    target_triples = {
        "x86_64": "x86_64-elf",
        "aarch64": "aarch64-elf",
        "riscv64": "riscv64-elf",
        "loongarch64": "loongarch64-elf"
    }
    target_triple = target_triples.get(architecture, f"{architecture}-elf")

    lld_emulations = {
        "x86_64": "elf_x86_64",
        "aarch64": "aarch64elf",
        "riscv64": "elf64lriscv",
        "loongarch64": "elf64loongarch"
    }
    lld_emulation = lld_emulations.get(architecture)
    libc_obj = None

    def get_c_flags(compiler, include_dir=None, allow_sse=False, gc_sections=False):
        cmd = [
            compiler,
            f"--target={target_triple}",
            "-ffreestanding",
            "-fno-pie",
            "-fno-stack-protector",
            "-fno-builtin",
            "-Wno-switch"
        ]
        if include_dir:
            include_dirs = include_dir if isinstance(include_dir, (list, tuple)) else [include_dir]
            cmd.extend(f"-I{directory}" for directory in include_dirs)
        if gc_sections:
            cmd.extend(["-ffunction-sections", "-fdata-sections"])
        if architecture == "x86_64":
            cmd.extend(["-mno-red-zone", "-m64"])
            if not allow_sse:
                cmd.extend([
                    "-mno-sse",
                    "-mno-sse2",
                    "-mno-mmx",
                    "-mno-avx"
                ])
        return cmd

    def make_lld_cmd(elf_path, obj_list, gc_sections=False):
        cmd = [
            lld_path,
            "-nostdlib",
            "-static",
            "-T", linker_script,
            "-o", elf_path
        ]
        if lld_emulation:
            cmd.extend(["-m", lld_emulation])
        if gc_sections:
            cmd.append("--gc-sections")
        cmd.extend(obj_list)
        if libc_obj:
            cmd.append(libc_obj)
        return cmd

    def collect_sources(dir_path):
        found = []
        for root, dirs, files in os.walk(dir_path):
            dirs[:] = [d for d in sorted(dirs) if not d.startswith("bin-")]
            for f in sorted(files):
                if f.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                    found.append(os.path.join(root, f))
        return found

    def compile_source_list(sources, base_dir, out_root, include_dir=None,
                            allow_sse=False, gc_sections=False):
        objs = []
        for src in sources:
            rel = os.path.relpath(src, base_dir)
            obj_p = os.path.join(out_root, rel.replace(os.path.sep, "_") + ".o")
            os.makedirs(os.path.dirname(obj_p), exist_ok=True)

            if src.endswith(".asm"):
                if architecture != "x86_64":
                    print("Error: .asm programs require x86_64 architecture for NASM.")
                    sys.exit(1)
                c_cmd = [nasm_path, "-felf64", src, "-o", obj_p]
            elif src.endswith((".cpp", ".cc")):
                c_cmd = get_c_flags(clangxx_path, include_dir, allow_sse=allow_sse,
                                    gc_sections=gc_sections) + ["-c", src, "-o", obj_p]
            else:
                c_cmd = get_c_flags(clang_path, include_dir, allow_sse=allow_sse,
                                    gc_sections=gc_sections) + ["-c", src, "-o", obj_p]

            run_command(c_cmd)
            objs.append(obj_p)
        return objs

    user_binaries = []
    system_binaries = []

    out_dir = os.path.abspath(f"programs/bin-{architecture}")
    replace_build_directory(out_dir)
    sys_out_dir = os.path.join(out_dir, "system")
    os.makedirs(out_dir, exist_ok=True)
    os.makedirs(sys_out_dir, exist_ok=True)

    libc_src = os.path.abspath(os.path.join("dogec", "stdlib.c"))
    libc_obj = os.path.join(out_dir, "libc.o")
    run_command(
        get_c_flags(clang_path, include_dir=os.path.abspath("dogec"))
        + ["-c", libc_src, "-o", libc_obj]
    )

    print(f"[BUILD] Compiling userland and system programs using {lld_path} and {linker_script}...")

    def compile_items_in(source_base, destination_dir, target_list, is_system_folder=False):
        if not os.path.exists(source_base):
            return

        cc_dir = os.path.join(source_base, "cc")
        standalone_cc = os.path.join(source_base, "cc.c")
        if os.path.isdir(cc_dir) or os.path.isfile(standalone_cc):
            cc_sources = []
            if os.path.isfile(standalone_cc):
                cc_sources.append(standalone_cc)
            if os.path.isdir(cc_dir):
                for s in collect_sources(cc_dir):
                    if os.path.abspath(s) not in [os.path.abspath(x) for x in cc_sources]:
                        cc_sources.append(s)

            if cc_sources:
                inc_dir = cc_dir if os.path.isdir(cc_dir) else source_base
                cc_out = os.path.join(destination_dir, "cc_objs")
                os.makedirs(cc_out, exist_ok=True)
                cc_objs = compile_source_list(
                    cc_sources, source_base, cc_out, include_dir=inc_dir, allow_sse=True
                )
                elf_path = os.path.join(destination_dir, "cc")
                run_command(make_lld_cmd(elf_path, cc_objs))
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print("[SUCCESS] Compiled package: cc")

        for item in sorted(os.listdir(source_base)):
            item_path = os.path.join(source_base, item)
            if item.startswith("bin-") or item == "cc" or item == "cc.c" or (not is_system_folder and item == "system"):
                continue

            if os.path.isfile(item_path) and item.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                prog_name, _ = os.path.splitext(item)
                obj_path = os.path.join(destination_dir, f"{prog_name}.o")
                elf_path = os.path.join(destination_dir, prog_name)

                is_cpp = item.endswith((".cpp", ".cc"))
                is_asm = item.endswith(".asm")

                if is_asm:
                    if architecture != "x86_64":
                        print("Error: .asm programs require x86_64 architecture for NASM.")
                        sys.exit(1)
                    run_command([nasm_path, "-felf64", item_path, "-o", obj_path])
                else:
                    compiler = clangxx_path if is_cpp else clang_path
                    compile_cmd = get_c_flags(compiler) + ["-c", item_path, "-o", obj_path]
                    run_command(compile_cmd)

                link_cmd = make_lld_cmd(elf_path, [obj_path])
                run_command(link_cmd)
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print(f"[SUCCESS] Compiled program: {prog_name}")

            elif os.path.isdir(item_path):
                prog_name = item
                sub_sources = collect_sources(item_path)
                if not sub_sources:
                    continue

                sub_out_dir = os.path.join(destination_dir, prog_name)
                os.makedirs(sub_out_dir, exist_ok=True)
                gc_sections = prog_name == "download"
                include_dirs = [item_path]
                if gc_sections:
                    include_dirs.extend([
                        os.path.abspath("dogec"),
                        os.path.join(item_path, "mbedtls", "include"),
                        os.path.join(item_path, "mbedtls", "library"),
                    ])
                obj_files = compile_source_list(
                    sub_sources, item_path, sub_out_dir,
                    include_dir=include_dirs, gc_sections=gc_sections
                )

                elf_path = os.path.join(destination_dir, prog_name)
                link_cmd = make_lld_cmd(elf_path, obj_files,
                                        gc_sections=gc_sections)

                run_command(link_cmd)
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print(f"[SUCCESS] Compiled package: {prog_name}")

    compile_items_in(programs_dir, out_dir, user_binaries, is_system_folder=False)

    sys_dir = os.path.join(programs_dir, "system")
    compile_items_in(sys_dir, sys_out_dir, system_binaries, is_system_folder=True)

    return user_binaries, system_binaries


def cleanup_kernel_elf():
    if os.path.exists("kernel.elf"):
        os.remove("kernel.elf")


def replace_build_directory(path):
    if not os.path.lexists(path):
        os.makedirs(path)
        return

    try:
        shutil.rmtree(path)
    except (PermissionError, OSError):
        replacement = f"{path}.root-owned-{os.getpid()}"
        os.rename(path, replacement)
        os.makedirs(path)


def exfat_name_hash(name):
    name = name.upper()
    checksum = 0
    for byte in name.encode("utf-16le")[::2]:
        checksum = ((checksum & 1) * 0x8000 + (checksum >> 1) + byte) & 0xffff
    return checksum


def inject_exfat_file_system(partition_path, user_binaries, system_binaries,
                             include_cc_test, architecture):
    run_command(["mkfs.exfat", "-n", "WINDOGEOS", partition_path],
                env=os.environ.copy())

    image = bytearray(open(partition_path, "rb").read())
    sector_size = 1 << image[108]
    sectors_per_cluster = 1 << image[109]
    cluster_size = sector_size * sectors_per_cluster
    fat_offset = struct.unpack_from("<I", image, 80)[0] * sector_size
    heap_offset = struct.unpack_from("<I", image, 88)[0] * sector_size
    cluster_count = struct.unpack_from("<I", image, 92)[0]
    root_cluster = struct.unpack_from("<I", image, 96)[0]

    def cluster_offset(cluster):
        return heap_offset + (cluster - 2) * cluster_size

    def read_cluster(cluster):
        start = cluster_offset(cluster)
        return image[start:start + cluster_size]

    def write_cluster(cluster, data):
        start = cluster_offset(cluster)
        image[start:start + len(data)] = data

    def find_free_cluster():
        root_data = read_cluster(root_cluster)
        bitmap_cluster = None
        for offset in range(0, cluster_size, 32):
            entry_type = root_data[offset]
            if entry_type == 0x81:
                bitmap_cluster = struct.unpack_from("<I", root_data, offset + 20)[0]
                break
        if bitmap_cluster is None:
            raise RuntimeError("exFAT allocation bitmap not found")

        bitmap_size = ((cluster_count + 7) // 8)
        bitmap = bytearray()
        current = bitmap_cluster
        while len(bitmap) < bitmap_size:
            chunk = read_cluster(current)
            bitmap.extend(chunk[:min(len(chunk), bitmap_size - len(bitmap))])
            current = struct.unpack_from("<I", image,
                                         fat_offset + current * 4)[0]

        for cluster_index in range(cluster_count):
            byte_index = cluster_index // 8
            bit_index = cluster_index % 8
            if not (bitmap[byte_index] & (1 << bit_index)):
                bitmap[byte_index] |= 1 << bit_index
                remaining = bitmap_size
                current = bitmap_cluster
                while remaining:
                    chunk = bytearray(read_cluster(current))
                    count = min(cluster_size, remaining)
                    chunk[:count] = bitmap[len(bitmap) - remaining:
                                           len(bitmap) - remaining + count]
                    write_cluster(current, chunk)
                    remaining -= count
                    current = struct.unpack_from("<I", image,
                                                 fat_offset + current * 4)[0]
                return cluster_index + 2
        raise RuntimeError("exFAT partition has no free clusters")

    def add_entry(directory_cluster, entries, size_hint=0):
        if len(entries) % 32 != 0:
            raise ValueError("exFAT directory entries must be a multiple of 32 bytes")

        slots_needed = len(entries) // 32
        current = directory_cluster
        prev_cluster = None

        while True:
            if current < 2 or current >= 0xFFFFFFF7:
                raise RuntimeError(f"Invalid exFAT directory cluster {current:#x}")

            data = bytearray(read_cluster(current))
            run_start = None
            run_slots = 0

            for slot_idx in range(cluster_size // 32):
                offset = slot_idx * 32
                if data[offset] in (0x00, 0x05):
                    if run_start is None:
                        run_start = offset
                    run_slots += 1
                    if run_slots == slots_needed:
                        data[run_start:run_start + len(entries)] = entries
                        write_cluster(current, data)
                        return
                else:
                    run_start = None
                    run_slots = 0

            next_cluster = struct.unpack_from("<I", image, fat_offset + current * 4)[0]
            if next_cluster >= 0xFFFFFFF7:
                prev_cluster = current
                break
            current = next_cluster

        new_cluster = find_free_cluster()
        write_cluster(new_cluster, bytearray(cluster_size))
        struct.pack_into("<I", image, fat_offset + prev_cluster * 4, new_cluster)
        struct.pack_into("<I", image, fat_offset + new_cluster * 4, 0xFFFFFFFF)

        new_data = bytearray(read_cluster(new_cluster))
        new_data[0:len(entries)] = entries
        write_cluster(new_cluster, new_data)

    def add_directory(directory_cluster, name):
        name_utf16 = name.encode("utf-16le")
        name_length = len(name_utf16) // 2
        cluster = find_free_cluster()
        write_cluster(cluster, bytearray(cluster_size))
        struct.pack_into("<I", image, fat_offset + cluster * 4, 0xffffffff)

        entries = bytearray(4 * 32)
        entries[0] = 0x85
        entries[1] = 2
        entries[2:4] = b"\0\0"
        struct.pack_into("<H", entries, 4, 0x0010)
        entries[32] = 0xc0
        entries[33] = 0x03
        entries[34] = 0
        entries[35] = name_length
        struct.pack_into("<H", entries, 36, exfat_name_hash(name))
        struct.pack_into("<Q", entries, 40, cluster_size)
        struct.pack_into("<I", entries, 52, cluster)
        struct.pack_into("<Q", entries, 56, cluster_size)
        entries[64] = 0xc1
        entries[65] = 0x00
        for index, code_unit in enumerate(name_utf16[:30]):
            pass
        name_units = name.encode("utf-16le")
        for index in range(0, min(len(name_units), 30), 2):
            code = struct.unpack_from("<H", name_units, index)[0]
            struct.pack_into("<H", entries, 66 + index, code)
        add_entry(directory_cluster, entries)
        return cluster

    def add_file(directory_cluster, name, source):
        data = open(source, "rb").read()
        cluster_count_needed = (len(data) + cluster_size - 1) // cluster_size
        if cluster_count_needed == 0:
            cluster_count_needed = 1
        first_cluster = find_free_cluster()
        cluster = first_cluster
        for index in range(cluster_count_needed):
            chunk = data[index * cluster_size:(index + 1) * cluster_size]
            write_cluster(cluster, chunk + b"\0" * (cluster_size - len(chunk)))
            struct.pack_into("<I", image, fat_offset + cluster * 4,
                             0xffffffff)
            if index + 1 < cluster_count_needed:
                next_cluster = find_free_cluster()
                struct.pack_into("<I", image, fat_offset + cluster * 4,
                                 next_cluster)
                cluster = next_cluster

        name_units = name.encode("utf-16le")
        name_length = len(name_units) // 2
        entries_needed = 3
        entries = bytearray(entries_needed * 32)
        entries[0] = 0x85
        entries[1] = entries_needed - 1
        struct.pack_into("<H", entries, 4, 0x0020)
        entries[32] = 0xc0
        entries[33] = 0x03
        entries[35] = name_length
        struct.pack_into("<H", entries, 36, exfat_name_hash(name))
        struct.pack_into("<Q", entries, 40, len(data))
        struct.pack_into("<I", entries, 52, first_cluster)
        struct.pack_into("<Q", entries, 56, len(data))
        entries[64] = 0xc1
        entries[65] = 0x00
        for index in range(0, min(len(name_units), 30), 2):
            code = struct.unpack_from("<H", name_units, index)[0]
            struct.pack_into("<H", entries, 66 + index, code)
        add_entry(directory_cluster, entries)

    directories = {
        "programs": add_directory(root_cluster, "programs"),
        "system": add_directory(root_cluster, "system"),
        "users": add_directory(root_cluster, "users"),
    }
    directories["include"] = add_directory(directories["programs"], "include")
    directories["libc"] = add_directory(directories["programs"], "libc")

    if include_cc_test:
        add_file(directories["users"], "cc-smoke.c", "tests/cc-smoke.c")

    for bin_path in user_binaries:
        if os.path.isfile(bin_path):
            program_name = os.path.basename(bin_path)
            if program_name in PACKAGED_PROGRAMS:
                add_file(directories["programs"], f"{program_name}.pkg", bin_path)
            else:
                add_file(directories["programs"], program_name, bin_path)
    for bin_path in system_binaries:
        if os.path.isfile(bin_path):
            add_file(directories["system"], os.path.basename(bin_path), bin_path)
    for header in sorted(os.listdir("dogec")):
        if header.endswith(".h"):
            add_file(directories["include"], header, os.path.join("dogec", header))

    libc_obj = os.path.abspath(os.path.join("programs", f"bin-{architecture}", "libc.o"))
    if os.path.isfile(libc_obj):
        add_file(directories["libc"], "libc.o", libc_obj)
    add_file(directories["libc"], "libc.c", os.path.join("dogec", "stdlib.c"))

    with open(partition_path, "wb") as partition_file:
        partition_file.write(image)
#!/usr/bin/env python3

import argparse
import curses
import os
import sys
import shutil
import struct
import subprocess
import tempfile
import select
import time

architecture = os.environ.get("ARCH", "x86_64")
firmware_mode = os.environ.get("FIRMWARE", "BIOS").upper()
IMAGE_NAME = f"WindogeOS-{architecture}"

BIN_DIR = os.path.abspath("binaries")
LIMINE = os.path.join(BIN_DIR, "limine")
OVMF = os.path.join(BIN_DIR, f"ovmf-code-{architecture}.fd")

LIMINE_BIOS_SYS = os.path.join(BIN_DIR, "limine-bios.sys")
LIMINE_BIOS_CD = os.path.join(BIN_DIR, "limine-bios-cd.bin")
LIMINE_UEFI_CD = os.path.join(BIN_DIR, "limine-uefi-cd.bin")

hdd_size_mib = 6
BOOT_PARTITION_SIZE_MIB = 1

USERLAND_PROGRAMS = (
    "A",
    "archive",
    "calc",
    "cc",
    "dogescript",
    "edit",
    "hexdump",
    "nettest",
    "ping",
    "sh",
    "spreadsheet",
    "sysinfo",
    "test",
    "vi",
)

DEFAULT_PACKAGED_PROGRAMS = ("vi", "spreadsheet", "archive")
PACKAGED_PROGRAMS = set(DEFAULT_PACKAGED_PROGRAMS)
KEEP_PROGRAMS = None
EXCLUDE_PROGRAMS = set()

USB_STICK_IMG = os.path.abspath("usb.img")

qemu_config = {
    "memory": "24M",
    "machine": [],
    "cpu": [],
    "drive": [
        "-drive", f"file={USB_STICK_IMG},if=none,id=usbstick,format=raw"
    ],
    "devices": [
        "-device", "qemu-xhci,id=xhci",
        "-device", "usb-kbd,bus=xhci.0",
        "-device", "usb-storage,bus=xhci.0,drive=usbstick"
    ],
    "firmware": []
}

boot_image_config = {
    "name": IMAGE_NAME,
    "efi_binary": None,
    "sgdisk_mbr_flags": []
}


def parse_csv_items(values):
    items = []
    if not values:
        return items
    for entry in values:
        for part in entry.split(","):
            name = part.strip()
            if name:
                items.append(name)
    return items


def discover_program_names():
    names = list(USERLAND_PROGRAMS)
    seen = set(names)
    programs_dir = os.path.abspath("programs")
    if os.path.isdir(programs_dir):
        cc_dir = os.path.join(programs_dir, "cc")
        standalone_cc = os.path.join(programs_dir, "cc.c")
        if (os.path.isdir(cc_dir) or os.path.isfile(standalone_cc)) and "cc" not in seen:
            names.append("cc")
            seen.add("cc")

        for item in sorted(os.listdir(programs_dir)):
            if item.startswith("bin-") or item in ("system", "cc", "cc.c"):
                continue
            item_path = os.path.join(programs_dir, item)
            if os.path.isfile(item_path) and item.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                prog_name, _ = os.path.splitext(item)
            elif os.path.isdir(item_path):
                prog_name = item
            else:
                continue
            if prog_name not in seen:
                names.append(prog_name)
                seen.add(prog_name)
    return names


def should_include_program(prog_name, is_system_folder=False):
    if prog_name in EXCLUDE_PROGRAMS:
        return False
    if KEEP_PROGRAMS is not None:
        return prog_name in KEEP_PROGRAMS
    return True


def is_packaged_program(prog_name):
    return prog_name in PACKAGED_PROGRAMS


def apply_program_filters(args):
    global KEEP_PROGRAMS, EXCLUDE_PROGRAMS, PACKAGED_PROGRAMS

    kept = parse_csv_items(getattr(args, "keep", []))
    excluded = parse_csv_items(getattr(args, "exclude", []))
    extra_pkgs = parse_csv_items(getattr(args, "packages", []))
    no_default_pkgs = bool(getattr(args, "no_default_packages", False))

    KEEP_PROGRAMS = set(kept) if kept else None
    EXCLUDE_PROGRAMS = set(excluded)

    pkgs = set() if no_default_pkgs else set(DEFAULT_PACKAGED_PROGRAMS)
    pkgs.update(extra_pkgs)
    PACKAGED_PROGRAMS = pkgs


def configure_target_platform():
    global architecture, firmware_mode, IMAGE_NAME, OVMF, USB_STICK_IMG

    IMAGE_NAME = f"WindogeOS-{architecture}"
    OVMF = os.path.join(BIN_DIR, f"ovmf-code-{architecture}.fd")
    USB_STICK_IMG = os.path.abspath("usb.img")
    boot_image_config["name"] = IMAGE_NAME
    qemu_config["drive"] = [
        "-drive", f"file={USB_STICK_IMG},if=none,id=usbstick,format=raw"
    ]

    if architecture == "x86_64":
        if firmware_mode == "UEFI":
            qemu_config["machine"] = ["-M", "q35"]
            qemu_config["firmware"] = [
                "-drive",
                f"if=pflash,unit=0,format=raw,file={OVMF},readonly=on"
            ]
            boot_image_config["sgdisk_mbr_flags"] = []
        elif firmware_mode == "BIOS":
            qemu_config["machine"] = ["-M", "pc"]
            qemu_config["firmware"] = []
            boot_image_config["sgdisk_mbr_flags"] = ["-m", "1"]
        else:
            sys.exit(f"Error: Unsupported firmware mode '{firmware_mode}'.")

        qemu_config["devices"] = ["-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0"]
        boot_image_config["efi_binary"] = "BOOTX64.EFI"
    else:
        if firmware_mode == "BIOS":
            sys.exit(f"Error: BIOS boot is not supported on target architecture {architecture}.")
        if firmware_mode != "UEFI":
            sys.exit(f"Error: Unsupported firmware mode '{firmware_mode}'.")

        qemu_config["machine"] = ["-M", "virt"]
        qemu_config["devices"] = ["-device", "ramfb", "-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0"]
        qemu_config["firmware"] = ["-drive", f"if=pflash,unit=0,format=raw,file={OVMF},readonly=on"]
        boot_image_config["sgdisk_mbr_flags"] = []

        if architecture == "aarch64":
            qemu_config["cpu"] = ["-cpu", "cortex-a72"]
            boot_image_config["efi_binary"] = "BOOTAA64.EFI"
        elif architecture == "riscv64":
            qemu_config["cpu"] = ["-cpu", "rv64"]
            boot_image_config["efi_binary"] = "BOOTRISCV64.EFI"
        elif architecture == "loongarch64":
            qemu_config["cpu"] = ["-cpu", "la464"]
            boot_image_config["efi_binary"] = "BOOTLOONGARCH64.EFI"
        else:
            sys.exit(f"Error: Unsupported architecture '{architecture}'.")


configure_target_platform()


def run_command(cmd, env=None, cwd=None):
    try:
        result = subprocess.run(
            cmd,
            cwd=cwd,
            env=env,
            text=True,
            capture_output=True,
            check=True
        )
        if result.stdout.strip():
            print(result.stdout)
        if result.stderr.strip():
            print(result.stderr)
        return result
    except subprocess.CalledProcessError as e:
        print("\n================================================")
        print("BUILD FAILED")
        print("================================================")
        if e.stdout:
            print("\n--- STDOUT ---")
            print(e.stdout)
        if e.stderr:
            print("\n--- STDERR ---")
            print(e.stderr)
        print(f"\nExit code: {e.returncode}")
        sys.exit(e.returncode)


def verify_build_dependencies():
    required = [LIMINE, LIMINE_UEFI_CD]

    if architecture == "x86_64":
        required += [LIMINE_BIOS_SYS, LIMINE_BIOS_CD]

    if firmware_mode == "UEFI":
        required.append(OVMF)

    missing = [f for f in required if not os.path.isfile(f)]

    if missing:
        print("\nMissing binaries:\n")
        for f in missing:
            print(f"  {f}")
        sys.exit(1)


def find_clang():
    for name in ["clang", "clang-18", "clang-17", "clang-16", "clang-15", "clang-14", "clang-13", "clang-12"]:
        path = shutil.which(name)
        if path:
            return path
    return "clang"


def clean_build_artifacts():
    removed = []

    def remove_if_untracked(path):
        if not os.path.lexists(path):
            return
        result = subprocess.run(
            ["git", "ls-files", "--", path],
            text=True,
            capture_output=True,
            check=True,
        )
        if result.stdout.strip():
            print(f"[CLEAN] Preserving tracked path: {path}")
            return
        if os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path)
        else:
            os.remove(path)
        removed.append(path)

    for path in (
        "kernel.elf",
        f"{boot_image_config['name']}.img",
    ):
        remove_if_untracked(path)

    for root in ("kernel", "programs"):
        remove_if_untracked(os.path.join(root, f"bin-{architecture}"))

    remove_if_untracked("__pycache__")

    if removed:
        print("[CLEAN] Removed:")
        for path in removed:
            print(f"  {path}")
    else:
        print("[CLEAN] No generated build artifacts found")


def compile_kernel_binary():
    verify_build_dependencies()
    env = os.environ.copy()

    clang_path = find_clang()
    clangxx_path = shutil.which("clang++") or "clang++"
    lld_path = shutil.which("ld.lld") or "ld.lld"
    nasm_path = shutil.which("nasm") or "nasm"

    if architecture == "x86_64":
        linker_script = os.path.abspath("linkers/x86_64.ld")
    elif architecture == "aarch64":
        linker_script = os.path.abspath("linkers/arm64.ld")
    else:
        linker_script = os.path.abspath(f"linkers/{architecture}.ld")

    if not os.path.isfile(linker_script):
        print(f"Error: Linker script not found at {linker_script}")
        sys.exit(1)

    obj_dir = os.path.abspath(f"kernel/bin-{architecture}")
    replace_build_directory(obj_dir)
    kernel_output = os.path.abspath("kernel.elf")

    kernel_src_dir = os.path.abspath("kernel")
    source_files = []
    if os.path.exists(kernel_src_dir):
        for root, dirs, files in os.walk(kernel_src_dir):
            if "bin-" in root:
                continue
            for file in files:
                if file.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                    source_files.append(os.path.join(root, file))

    if not source_files:
        print("Error: No kernel source files found in 'kernel/' directory!")
        sys.exit(1)

    target_triples = {
        "x86_64": "x86_64-elf",
        "aarch64": "aarch64-elf",
        "riscv64": "riscv64-elf",
        "loongarch64": "loongarch64-elf"
    }
    target_triple = target_triples.get(architecture, f"{architecture}-elf")

    object_files = []
    print(f"[BUILD] Compiling kernel for target triple '{target_triple}'...")

    for src in source_files:
        rel_path = os.path.relpath(src, kernel_src_dir)
        obj_name = os.path.splitext(rel_path)[0] + ".o"
        obj_path = os.path.join(obj_dir, obj_name)
        os.makedirs(os.path.dirname(obj_path), exist_ok=True)

        if src.endswith(".asm") and architecture == "x86_64":
            compile_cmd = [
                nasm_path,
                "-felf64",
                src,
                "-o", obj_path
            ]
        elif src.endswith((".asm", ".s", ".S")) and architecture != "x86_64":
            compile_cmd = [
                clang_path,
                f"--target={target_triple}",
                "-c", src,
                "-o", obj_path
            ]
        elif src.endswith((".cpp", ".cc")):
            compile_cmd = [
                clangxx_path,
                f"--target={target_triple}",
                "-Ikernel/headers",
                "-ffreestanding",
                "-fno-pie",
                "-mcmodel=kernel",
                "-mno-sse",
                "-mno-mmx",
                "-mno-sse2",
                "-mno-avx",
                "-fno-stack-protector",
                "-c", src,
                "-o", obj_path
            ]
            if architecture == "x86_64":
                compile_cmd.extend(["-mno-red-zone", "-m64"])
        else:
            compile_cmd = [
                clang_path,
                f"--target={target_triple}",
                "-Ikernel/headers",
                "-ffreestanding",
                "-fno-pie",
                "-mcmodel=kernel",
                "-fno-stack-protector",
                "-mno-sse",
                "-mno-mmx",
                "-mno-sse2",
                "-mno-avx",
                "-c", src,
                "-o", obj_path
            ]
            if architecture == "x86_64":
                compile_cmd.extend(["-mno-red-zone", "-m64"])

        run_command(compile_cmd, env=env)
        object_files.append(obj_path)

    print(f"[LINK] Linking kernel binary to {kernel_output} using {lld_path}...")
    link_cmd = [
        lld_path,
        "-nostdlib",
        "-static",
        "-T", linker_script,
        "-o", kernel_output
    ] + object_files

    run_command(link_cmd, env=env)
    print(f"[SUCCESS] Kernel compiled successfully at {kernel_output}")
    return obj_dir


def inspect_and_stamp_elf(elf_path):
    with open(elf_path, "r+b") as f:
        header = f.read(64)
        if len(header) < 64 or header[:4] != b"\x7fELF":
            raise RuntimeError(f"Output file is not a valid ELF binary: {elf_path}")

        ei_class = header[4]
        ei_data = header[5]
        endian = "<" if ei_data == 1 else ">"

        if ei_class == 2:
            e_type, e_machine, _, e_entry, e_phoff = struct.unpack_from(endian + "HHIQQ", header, 16)
            e_phentsize, e_phnum = struct.unpack_from(endian + "HH", header, 54)
        else:
            e_type, e_machine = struct.unpack_from(endian + "HH", header, 16)
            e_entry = 0
            e_phoff = 0
            e_phentsize = 0
            e_phnum = 0

        f.seek(7)
        f.write(b"\x44")

        print(
            f"  [ELF] {os.path.basename(elf_path)}: "
            f"type={e_type} mach={e_machine} entry=0x{e_entry:x} "
            f"phoff=0x{e_phoff:x} phnum={e_phnum} phentsize={e_phentsize}"
        )

        if ei_class == 2 and e_phoff > 0 and e_phentsize >= 56 and e_phnum > 0:
            f.seek(e_phoff)
            ph_table = f.read(e_phnum * e_phentsize)
            for idx in range(e_phnum):
                entry = ph_table[idx * e_phentsize:(idx + 1) * e_phentsize]
                if len(entry) < 56:
                    break
                p_type, p_flags, p_offset, p_vaddr, _, p_filesz, p_memsz = struct.unpack_from(
                    endian + "IIQQQQQ", entry, 0
                )
                if p_type == 1:
                    print(
                        f"    PT_LOAD[{idx}] flags=0x{p_flags:x} off=0x{p_offset:x} "
                        f"vaddr=0x{p_vaddr:x} filesz=0x{p_filesz:x} memsz=0x{p_memsz:x}"
                    )


def compile_userland_programs():
    programs_dir = os.path.abspath("programs")
    if not os.path.exists(programs_dir):
        print("[Build Info] 'programs/' directory not found. Skipping userland compilation.")
        return [], []

    linker_script = os.path.abspath("linkers/apps_elf.ld")
    if not os.path.isfile(linker_script):
        print(f"Error: Userland linker script not found at {linker_script}")
        sys.exit(1)

    clang_path = find_clang()
    clangxx_path = shutil.which("clang++") or "clang++"
    nasm_path = shutil.which("nasm") or "nasm"
    lld_path = shutil.which("ld.lld") or "ld.lld"

    target_triples = {
        "x86_64": "x86_64-elf",
        "aarch64": "aarch64-elf",
        "riscv64": "riscv64-elf",
        "loongarch64": "loongarch64-elf"
    }
    target_triple = target_triples.get(architecture, f"{architecture}-elf")

    lld_emulations = {
        "x86_64": "elf_x86_64",
        "aarch64": "aarch64elf",
        "riscv64": "elf64lriscv",
        "loongarch64": "elf64loongarch"
    }
    lld_emulation = lld_emulations.get(architecture)
    libc_obj = None

    def get_c_flags(compiler, include_dir=None, allow_sse=False, gc_sections=False):
        cmd = [
            compiler,
            f"--target={target_triple}",
            "-ffreestanding",
            "-fno-pie",
            "-fno-stack-protector",
            "-fno-builtin",
            "-Wno-switch"
        ]
        if include_dir:
            include_dirs = include_dir if isinstance(include_dir, (list, tuple)) else [include_dir]
            cmd.extend(f"-I{directory}" for directory in include_dirs)
        if gc_sections:
            cmd.extend(["-ffunction-sections", "-fdata-sections"])
        if architecture == "x86_64":
            cmd.extend(["-mno-red-zone", "-m64"])
            if not allow_sse:
                cmd.extend([
                    "-mno-sse",
                    "-mno-sse2",
                    "-mno-mmx",
                    "-mno-avx"
                ])
        return cmd

    def make_lld_cmd(elf_path, obj_list, gc_sections=False):
        cmd = [
            lld_path,
            "-nostdlib",
            "-static",
            "-T", linker_script,
            "-o", elf_path
        ]
        if lld_emulation:
            cmd.extend(["-m", lld_emulation])
        if gc_sections:
            cmd.append("--gc-sections")
        cmd.extend(obj_list)
        if libc_obj:
            cmd.append(libc_obj)
        return cmd

    def collect_sources(dir_path):
        found = []
        for root, dirs, files in os.walk(dir_path):
            dirs[:] = [d for d in sorted(dirs) if not d.startswith("bin-")]
            for f in sorted(files):
                if f.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                    found.append(os.path.join(root, f))
        return found

    def compile_source_list(sources, base_dir, out_root, include_dir=None,
                            allow_sse=False, gc_sections=False):
        objs = []
        for src in sources:
            rel = os.path.relpath(src, base_dir)
            obj_p = os.path.join(out_root, rel.replace(os.path.sep, "_") + ".o")
            os.makedirs(os.path.dirname(obj_p), exist_ok=True)

            if src.endswith(".asm"):
                if architecture != "x86_64":
                    print("Error: .asm programs require x86_64 architecture for NASM.")
                    sys.exit(1)
                c_cmd = [nasm_path, "-felf64", src, "-o", obj_p]
            elif src.endswith((".cpp", ".cc")):
                c_cmd = get_c_flags(clangxx_path, include_dir, allow_sse=allow_sse,
                                    gc_sections=gc_sections) + ["-c", src, "-o", obj_p]
            else:
                c_cmd = get_c_flags(clang_path, include_dir, allow_sse=allow_sse,
                                    gc_sections=gc_sections) + ["-c", src, "-o", obj_p]

            run_command(c_cmd)
            objs.append(obj_p)
        return objs

    user_binaries = []
    system_binaries = []

    out_dir = os.path.abspath(f"programs/bin-{architecture}")
    replace_build_directory(out_dir)
    sys_out_dir = os.path.join(out_dir, "system")
    os.makedirs(out_dir, exist_ok=True)
    os.makedirs(sys_out_dir, exist_ok=True)

    libc_src = os.path.abspath(os.path.join("dogec", "stdlib.c"))
    libc_obj = os.path.join(out_dir, "libc.o")
    run_command(
        get_c_flags(clang_path, include_dir=os.path.abspath("dogec"))
        + ["-c", libc_src, "-o", libc_obj]
    )

    print(f"[BUILD] Compiling userland and system programs using {lld_path} and {linker_script}...")

    def compile_items_in(source_base, destination_dir, target_list, is_system_folder=False):
        if not os.path.exists(source_base):
            return

        cc_dir = os.path.join(source_base, "cc")
        standalone_cc = os.path.join(source_base, "cc.c")
        if (os.path.isdir(cc_dir) or os.path.isfile(standalone_cc)) and should_include_program("cc", is_system_folder):
            cc_sources = []
            if os.path.isfile(standalone_cc):
                cc_sources.append(standalone_cc)
            if os.path.isdir(cc_dir):
                for s in collect_sources(cc_dir):
                    if os.path.abspath(s) not in [os.path.abspath(x) for x in cc_sources]:
                        cc_sources.append(s)

            if cc_sources:
                inc_dir = cc_dir if os.path.isdir(cc_dir) else source_base
                cc_out = os.path.join(destination_dir, "cc_objs")
                os.makedirs(cc_out, exist_ok=True)
                cc_objs = compile_source_list(
                    cc_sources, source_base, cc_out, include_dir=inc_dir, allow_sse=True
                )
                elf_path = os.path.join(destination_dir, "cc")
                run_command(make_lld_cmd(elf_path, cc_objs))
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print("[SUCCESS] Compiled package: cc")

        for item in sorted(os.listdir(source_base)):
            item_path = os.path.join(source_base, item)
            if item.startswith("bin-") or item == "cc" or item == "cc.c" or (not is_system_folder and item == "system"):
                continue

            if os.path.isfile(item_path) and item.endswith((".c", ".cpp", ".cc", ".s", ".S", ".asm")):
                prog_name, _ = os.path.splitext(item)
                if not should_include_program(prog_name, is_system_folder):
                    print(f"[SKIP] Excluded program: {prog_name}")
                    continue

                obj_path = os.path.join(destination_dir, f"{prog_name}.o")
                elf_path = os.path.join(destination_dir, prog_name)

                is_cpp = item.endswith((".cpp", ".cc"))
                is_asm = item.endswith(".asm")

                if is_asm:
                    if architecture != "x86_64":
                        print("Error: .asm programs require x86_64 architecture for NASM.")
                        sys.exit(1)
                    run_command([nasm_path, "-felf64", item_path, "-o", obj_path])
                else:
                    compiler = clangxx_path if is_cpp else clang_path
                    compile_cmd = get_c_flags(compiler) + ["-c", item_path, "-o", obj_path]
                    run_command(compile_cmd)

                link_cmd = make_lld_cmd(elf_path, [obj_path])
                run_command(link_cmd)
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print(f"[SUCCESS] Compiled program: {prog_name}")

            elif os.path.isdir(item_path):
                prog_name = item
                if not should_include_program(prog_name, is_system_folder):
                    print(f"[SKIP] Excluded program: {prog_name}")
                    continue

                sub_sources = collect_sources(item_path)
                if not sub_sources:
                    continue

                sub_out_dir = os.path.join(destination_dir, prog_name)
                os.makedirs(sub_out_dir, exist_ok=True)
                gc_sections = prog_name == "download"
                include_dirs = [item_path]
                if gc_sections:
                    include_dirs.extend([
                        os.path.abspath("dogec"),
                        os.path.join(item_path, "mbedtls", "include"),
                        os.path.join(item_path, "mbedtls", "library"),
                    ])
                obj_files = compile_source_list(
                    sub_sources, item_path, sub_out_dir,
                    include_dir=include_dirs, gc_sections=gc_sections
                )

                elf_path = os.path.join(destination_dir, prog_name)
                link_cmd = make_lld_cmd(elf_path, obj_files,
                                        gc_sections=gc_sections)

                run_command(link_cmd)
                inspect_and_stamp_elf(elf_path)
                target_list.append(elf_path)
                print(f"[SUCCESS] Compiled package: {prog_name}")

    compile_items_in(programs_dir, out_dir, user_binaries, is_system_folder=False)

    sys_dir = os.path.join(programs_dir, "system")
    compile_items_in(sys_dir, sys_out_dir, system_binaries, is_system_folder=True)

    return user_binaries, system_binaries


def cleanup_kernel_elf():
    if os.path.exists("kernel.elf"):
        os.remove("kernel.elf")


def replace_build_directory(path):
    if not os.path.lexists(path):
        os.makedirs(path)
        return

    try:
        shutil.rmtree(path)
    except (PermissionError, OSError):
        replacement = f"{path}.root-owned-{os.getpid()}"
        os.rename(path, replacement)
        os.makedirs(path)


def exfat_name_hash(name):
    name = name.upper()
    checksum = 0
    for byte in name.encode("utf-16le")[::2]:
        checksum = ((checksum & 1) * 0x8000 + (checksum >> 1) + byte) & 0xffff
    return checksum


def inject_exfat_file_system(partition_path, user_binaries, system_binaries,
                             include_cc_test, architecture):
    run_command(["mkfs.exfat", "-n", "WINDOGEOS", partition_path],
                env=os.environ.copy())

    image = bytearray(open(partition_path, "rb").read())
    sector_size = 1 << image[108]
    sectors_per_cluster = 1 << image[109]
    cluster_size = sector_size * sectors_per_cluster
    fat_offset = struct.unpack_from("<I", image, 80)[0] * sector_size
    heap_offset = struct.unpack_from("<I", image, 88)[0] * sector_size
    cluster_count = struct.unpack_from("<I", image, 92)[0]
    root_cluster = struct.unpack_from("<I", image, 96)[0]

    def cluster_offset(cluster):
        return heap_offset + (cluster - 2) * cluster_size

    def read_cluster(cluster):
        start = cluster_offset(cluster)
        return image[start:start + cluster_size]

    def write_cluster(cluster, data):
        start = cluster_offset(cluster)
        image[start:start + len(data)] = data

    def find_free_cluster():
        root_data = read_cluster(root_cluster)
        bitmap_cluster = None
        for offset in range(0, cluster_size, 32):
            entry_type = root_data[offset]
            if entry_type == 0x81:
                bitmap_cluster = struct.unpack_from("<I", root_data, offset + 20)[0]
                break
        if bitmap_cluster is None:
            raise RuntimeError("exFAT allocation bitmap not found")

        bitmap_size = ((cluster_count + 7) // 8)
        bitmap = bytearray()
        current = bitmap_cluster
        while len(bitmap) < bitmap_size:
            chunk = read_cluster(current)
            bitmap.extend(chunk[:min(len(chunk), bitmap_size - len(bitmap))])
            current = struct.unpack_from("<I", image,
                                         fat_offset + current * 4)[0]

        for cluster_index in range(cluster_count):
            byte_index = cluster_index // 8
            bit_index = cluster_index % 8
            if not (bitmap[byte_index] & (1 << bit_index)):
                bitmap[byte_index] |= 1 << bit_index
                remaining = bitmap_size
                current = bitmap_cluster
                while remaining:
                    chunk = bytearray(read_cluster(current))
                    count = min(cluster_size, remaining)
                    chunk[:count] = bitmap[len(bitmap) - remaining:
                                           len(bitmap) - remaining + count]
                    write_cluster(current, chunk)
                    remaining -= count
                    current = struct.unpack_from("<I", image,
                                                 fat_offset + current * 4)[0]
                return cluster_index + 2
        raise RuntimeError("exFAT partition has no free clusters")

    def add_entry(directory_cluster, entries, size_hint=0):
        if len(entries) % 32 != 0:
            raise ValueError("exFAT directory entries must be a multiple of 32 bytes")

        slots_needed = len(entries) // 32
        current = directory_cluster
        prev_cluster = None

        while True:
            if current < 2 or current >= 0xFFFFFFF7:
                raise RuntimeError(f"Invalid exFAT directory cluster {current:#x}")

            data = bytearray(read_cluster(current))
            run_start = None
            run_slots = 0

            for slot_idx in range(cluster_size // 32):
                offset = slot_idx * 32
                if data[offset] in (0x00, 0x05):
                    if run_start is None:
                        run_start = offset
                    run_slots += 1
                    if run_slots == slots_needed:
                        data[run_start:run_start + len(entries)] = entries
                        write_cluster(current, data)
                        return
                else:
                    run_start = None
                    run_slots = 0

            next_cluster = struct.unpack_from("<I", image, fat_offset + current * 4)[0]
            if next_cluster >= 0xFFFFFFF7:
                prev_cluster = current
                break
            current = next_cluster

        new_cluster = find_free_cluster()
        write_cluster(new_cluster, bytearray(cluster_size))
        struct.pack_into("<I", image, fat_offset + prev_cluster * 4, new_cluster)
        struct.pack_into("<I", image, fat_offset + new_cluster * 4, 0xFFFFFFFF)

        new_data = bytearray(read_cluster(new_cluster))
        new_data[0:len(entries)] = entries
        write_cluster(new_cluster, new_data)

    def add_directory(directory_cluster, name):
        name_utf16 = name.encode("utf-16le")
        name_length = len(name_utf16) // 2
        cluster = find_free_cluster()
        write_cluster(cluster, bytearray(cluster_size))
        struct.pack_into("<I", image, fat_offset + cluster * 4, 0xffffffff)

        entries = bytearray(4 * 32)
        entries[0] = 0x85
        entries[1] = 2
        entries[2:4] = b"\0\0"
        struct.pack_into("<H", entries, 4, 0x0010)
        entries[32] = 0xc0
        entries[33] = 0x03
        entries[34] = 0
        entries[35] = name_length
        struct.pack_into("<H", entries, 36, exfat_name_hash(name))
        struct.pack_into("<Q", entries, 40, cluster_size)
        struct.pack_into("<I", entries, 52, cluster)
        struct.pack_into("<Q", entries, 56, cluster_size)
        entries[64] = 0xc1
        entries[65] = 0x00
        name_units = name.encode("utf-16le")
        for index in range(0, min(len(name_units), 30), 2):
            code = struct.unpack_from("<H", name_units, index)[0]
            struct.pack_into("<H", entries, 66 + index, code)
        add_entry(directory_cluster, entries)
        return cluster

    def add_file(directory_cluster, name, source):
        data = open(source, "rb").read()
        cluster_count_needed = (len(data) + cluster_size - 1) // cluster_size
        if cluster_count_needed == 0:
            cluster_count_needed = 1
        first_cluster = find_free_cluster()
        cluster = first_cluster
        for index in range(cluster_count_needed):
            chunk = data[index * cluster_size:(index + 1) * cluster_size]
            write_cluster(cluster, chunk + b"\0" * (cluster_size - len(chunk)))
            struct.pack_into("<I", image, fat_offset + cluster * 4,
                             0xffffffff)
            if index + 1 < cluster_count_needed:
                next_cluster = find_free_cluster()
                struct.pack_into("<I", image, fat_offset + cluster * 4,
                                 next_cluster)
                cluster = next_cluster

        name_units = name.encode("utf-16le")
        name_length = len(name_units) // 2
        entries_needed = 3
        entries = bytearray(entries_needed * 32)
        entries[0] = 0x85
        entries[1] = entries_needed - 1
        struct.pack_into("<H", entries, 4, 0x0020)
        entries[32] = 0xc0
        entries[33] = 0x03
        entries[35] = name_length
        struct.pack_into("<H", entries, 36, exfat_name_hash(name))
        struct.pack_into("<Q", entries, 40, len(data))
        struct.pack_into("<I", entries, 52, first_cluster)
        struct.pack_into("<Q", entries, 56, len(data))
        entries[64] = 0xc1
        entries[65] = 0x00
        for index in range(0, min(len(name_units), 30), 2):
            code = struct.unpack_from("<H", name_units, index)[0]
            struct.pack_into("<H", entries, 66 + index, code)
        add_entry(directory_cluster, entries)

    directories = {
        "programs": add_directory(root_cluster, "programs"),
        "system": add_directory(root_cluster, "system"),
        "users": add_directory(root_cluster, "users"),
    }
    directories["include"] = add_directory(directories["programs"], "include")
    directories["libc"] = add_directory(directories["programs"], "libc")

    if include_cc_test and os.path.isfile("tests/cc-smoke.c"):
        add_file(directories["users"], "cc-smoke.c", "tests/cc-smoke.c")

    for bin_path in user_binaries:
        if os.path.isfile(bin_path):
            program_name = os.path.basename(bin_path)
            if is_packaged_program(program_name):
                add_file(directories["programs"], f"{program_name}.pkg", bin_path)
            else:
                add_file(directories["programs"], program_name, bin_path)
    for bin_path in system_binaries:
        if os.path.isfile(bin_path):
            add_file(directories["system"], os.path.basename(bin_path), bin_path)
    for header in sorted(os.listdir("dogec")):
        if header.endswith(".h"):
            add_file(directories["include"], header, os.path.join("dogec", header))

    libc_obj = os.path.abspath(os.path.join("programs", f"bin-{architecture}", "libc.o"))
    if os.path.isfile(libc_obj):
        add_file(directories["libc"], "libc.o", libc_obj)
    add_file(directories["libc"], "libc.c", os.path.join("dogec", "stdlib.c"))

    with open(partition_path, "wb") as partition_file:
        partition_file.write(image)


def generate_hdd_image(include_cc_test=False):
    obj_dir = compile_kernel_binary()
    user_binaries, system_binaries = compile_userland_programs()

    img_target = f"{boot_image_config['name']}.img"
    print(f"Compiling structured dual-partition disk ({firmware_mode} mode): {img_target}")

    if os.path.exists(img_target):
        os.remove(img_target)

    with open(img_target, "wb") as f:
        f.truncate(hdd_size_mib * 1024 * 1024)

    system_environment = os.environ.copy()
    system_environment["PATH"] = system_environment.get("PATH", "") + ":/usr/sbin:/sbin"

    partition_type_p1 = "ef00" if firmware_mode == "UEFI" else "8300"
    p2_start = 4096
    total_sectors = (hdd_size_mib * 1024 * 1024) // 512
    p2_end = total_sectors - 2048

    sgdisk_command = [
        "sgdisk",
        img_target,
        "-n", "1:2048:4095",
        "-t", f"1:{partition_type_p1}",
        "-n", f"2:{p2_start}:{p2_end}",
        "-t", "2:8300"
    ]
    sgdisk_command.extend(boot_image_config["sgdisk_mbr_flags"])

    run_command(sgdisk_command, env=system_environment)

    if firmware_mode == "BIOS" and architecture == "x86_64" and os.path.exists(LIMINE):
        run_command([LIMINE, "bios-install", img_target], env=system_environment)

    boot_offset = 2048 * 512
    boot_size = (4095 - 2048 + 1) * 512
    esp_image = None
    if firmware_mode == "UEFI":
        esp_fd, esp_image = tempfile.mkstemp(prefix="windoge-esp-", suffix=".img")
        os.close(esp_fd)
        with open(esp_image, "wb") as esp_file:
            esp_file.truncate(boot_size)
        boot_volume = esp_image
    else:
        boot_volume = f"{img_target}@@{boot_offset}"

    try:
        run_command(["mformat", "-i", boot_volume, "-v", "BOOT"], env=system_environment)
        run_command(["mmd", "-i", boot_volume, "::/boot"], env=system_environment)
        run_command(["mmd", "-i", boot_volume, "::/boot/limine"], env=system_environment)

        if firmware_mode == "UEFI":
            run_command(["mmd", "-i", boot_volume, "::/EFI"], env=system_environment)
            run_command(["mmd", "-i", boot_volume, "::/EFI/BOOT"], env=system_environment)

        run_command(["mcopy", "-i", boot_volume, "kernel.elf", "::/boot/kernel.elf"], env=system_environment)

        if os.path.exists("limine.conf"):
            run_command(["mcopy", "-i", boot_volume, "limine.conf", "::/limine.conf"], env=system_environment)
            run_command(["mcopy", "-i", boot_volume, "limine.conf", "::/boot/limine/limine.conf"], env=system_environment)

        if firmware_mode == "BIOS" and architecture == "x86_64":
            if os.path.exists(LIMINE_BIOS_SYS):
                run_command(["mcopy", "-i", boot_volume, LIMINE_BIOS_SYS, "::/boot/limine/limine-bios.sys"], env=system_environment)
        else:
            efi_filename = boot_image_config.get("efi_binary")
            uefi_bootloader = os.path.join(BIN_DIR, efi_filename) if efi_filename else ""
            if uefi_bootloader and os.path.exists(uefi_bootloader):
                run_command(["mcopy", "-i", boot_volume, uefi_bootloader, f"::/EFI/BOOT/{efi_filename}"], env=system_environment)

        if firmware_mode == "UEFI" and esp_image:
            with open(esp_image, "rb") as src_f, open(img_target, "r+b") as dst_f:
                dst_f.seek(boot_offset)
                shutil.copyfileobj(src_f, dst_f)
    finally:
        if esp_image is not None and os.path.exists(esp_image):
            os.remove(esp_image)

    p2_offset_bytes = p2_start * 512
    p2_bytes_count = (p2_end - p2_start + 1) * 512

    injected_programs = []
    injected_systems = []
    injected_packages = []
    partition_fd, partition_path = tempfile.mkstemp(
        prefix="windoge-p2-", suffix=".img"
    )
    os.close(partition_fd)

    try:
        with open(partition_path, "wb") as partition_file:
            partition_file.truncate(p2_bytes_count)

        inject_exfat_file_system(
            partition_path,
            user_binaries,
            system_binaries,
            include_cc_test,
            architecture,
        )

        with open(partition_path, "rb") as src_file, open(img_target, "r+b") as dst_file:
            dst_file.seek(p2_offset_bytes)
            shutil.copyfileobj(src_file, dst_file)

        for bin_path in user_binaries:
            if os.path.isfile(bin_path):
                prog_name = os.path.basename(bin_path)
                if is_packaged_program(prog_name):
                    injected_packages.append(prog_name)
                else:
                    injected_programs.append(prog_name)
        for bin_path in system_binaries:
            if os.path.isfile(bin_path):
                injected_systems.append(os.path.basename(bin_path))
    finally:
        if os.path.exists(partition_path):
            os.remove(partition_path)

    shutil.rmtree(obj_dir, ignore_errors=True)
    cleanup_kernel_elf()

    print("Things injected to /programs:")
    if injected_programs:
        for prog in injected_programs:
            print(f"PROGRAM > {prog}")
    else:
        print("  (No userland programs found/injected)")

    print("Things injected to /system:")
    if injected_systems:
        for sys_item in injected_systems:
            print(f"SYSTEM > {sys_item}")
    else:
        print("  (No system programs found/injected)")

    print("Things injected as packages to /programs:")
    if injected_packages:
        for package in injected_packages:
            print(f"PACKAGE > {package}.pkg")
    else:
        print("  (No packages injected)")

    print(f"[SUCCESS] Disk image generated successfully: {img_target}")


def execute_qemu_hdd(test_commands=None, expected_output=None,
                     timeout_seconds=0, boot_output_marker=None,
                     boot_failure_marker=None):
    img_target = f"{boot_image_config['name']}.img"
    if not os.path.exists(img_target):
        print(f"Error: Disk image '{img_target}' not found. Build it first using: python compile.py all-img")
        sys.exit(1)

    machine_args = list(qemu_config.get("machine") or ["-M", "q35"])
    if architecture == "x86_64" and len(machine_args) == 2 and machine_args[0] == "-M":
        machine_args[1] = f"{machine_args[1]},pcspk-audiodev=snd0"

    capture_path = "net.pcap"
    qemu_log_path = "qemu.log"
    run_log_path = "windoge.log"
    temporary_paths = []
    if test_commands or boot_output_marker:
        for suffix in [".pcap", ".qemu.log"]:
            fd, path = tempfile.mkstemp(prefix="windoge-test", suffix=suffix)
            os.close(fd)
            temporary_paths.append(path)
        capture_path, qemu_log_path = temporary_paths
        run_log_path = temporary_paths[1] + ".run"
        temporary_paths.append(run_log_path)

    qemu_arguments = [
        f"qemu-system-{architecture}",
        "-audiodev", "none,id=snd0",
    ] + machine_args + [
        "-drive", f"id=disk,file={img_target},format=raw,if=none",
        "-device", "nvme,drive=disk,serial=windoge-nvme",
        "-netdev", "user,id=net0",
        "-device", "e1000,netdev=net0",
        "-object", f"filter-dump,id=f1,netdev=net0,file={capture_path}",
        "-serial", "stdio",
        "-d", "int,cpu_reset,mmu",
        "-D", qemu_log_path,
    ]
    if test_commands or boot_output_marker:
        qemu_arguments += ["-display", "none"]

    if qemu_config.get("cpu"):
        qemu_arguments += qemu_config["cpu"]

    config_devices = qemu_config.get("devices", [])
    qemu_arguments += config_devices
    qemu_arguments += ["-m", qemu_config["memory"]]

    if qemu_config.get("firmware"):
        qemu_arguments += qemu_config["firmware"]

    print(f"[QEMU] Running command: {' '.join(qemu_arguments)}")

    output = bytearray()

    def wait_for_output(process, marker, start, deadline, failure_marker=None):
        while marker not in output[start:]:
            if failure_marker and failure_marker in output[start:]:
                tail = output[-2048:].decode("utf-8", errors="replace")
                raise RuntimeError(
                    f"QEMU reported {failure_marker!r} before {marker!r}:\n{tail}"
                )
            if process.poll() is not None:
                tail = output[-2048:].decode("utf-8", errors="replace")
                raise RuntimeError(f"QEMU exited before {marker!r} appeared:\n{tail}")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                tail = output[-2048:].decode("utf-8", errors="replace")
                raise RuntimeError(f"Timed out waiting for {marker!r}:\n{tail}")
            readable, _, _ = select.select([process.stdout], [], [],
                                            min(0.1, remaining))
            if readable:
                chunk = os.read(process.stdout.fileno(), 4096)
                if chunk:
                    output.extend(chunk)

    try:
        with open(run_log_path, "w") as log_file:
            process = subprocess.Popen(
                qemu_arguments,
                stdin=subprocess.PIPE if test_commands else None,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                bufsize=0
            )
            if test_commands or boot_output_marker:
                try:
                    deadline = time.monotonic() + (timeout_seconds or 90)
                    if boot_output_marker:
                        wait_for_output(
                            process, boot_output_marker.encode("utf-8"), 0, deadline,
                            boot_failure_marker.encode("utf-8")
                            if boot_failure_marker else None,
                        )
                    else:
                        wait_for_output(process, b"> ", 0, deadline)
                        for command in test_commands:
                            start = len(output)
                            process.stdin.write((command + "\n").encode("utf-8"))
                            process.stdin.flush()
                            marker = expected_output.encode("utf-8") if (
                                expected_output and command == test_commands[-1]
                            ) else b"> "
                            wait_for_output(process, marker, start, deadline)
                    process.terminate()
                    process.wait(timeout=5)
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait()
                    if process.stdin:
                        process.stdin.close()
                    if process.stdout:
                        process.stdout.close()
                decoded_output = output.decode("utf-8", errors="replace")
                log_file.write(decoded_output)
                if expected_output and expected_output not in decoded_output:
                    raise RuntimeError(
                        f"QEMU did not print the expected output {expected_output!r}"
                    )
                print(decoded_output)
                if test_commands:
                    print("[SUCCESS] In-OS test passed")
                else:
                    print("[SUCCESS] QEMU network boot test passed")
            else:
                for line in process.stdout:
                    decoded_line = line.decode("utf-8", errors="replace")
                    sys.stdout.write(decoded_line)
                    sys.stdout.flush()
                    log_file.write(decoded_line)
                    log_file.flush()
                process.wait()
    except RuntimeError as error:
        print(f"[FAIL] {error}")
        sys.exit(1)
    finally:
        for path in temporary_paths:
            if os.path.exists(path):
                os.remove(path)


def _initial_program_modes():
    modes = {}
    for name in discover_program_names():
        if name in EXCLUDE_PROGRAMS:
            modes[name] = "skip"
        elif KEEP_PROGRAMS is not None and name not in KEEP_PROGRAMS:
            modes[name] = "skip"
        elif name in PACKAGED_PROGRAMS:
            modes[name] = "pkg"
        else:
            modes[name] = "keep"
    return modes


def _cycle_mode(mode):
    order = ("keep", "pkg", "skip")
    return order[(order.index(mode) + 1) % len(order)]


def _finalize_menu_selection(prog_names, modes, no_default_pkgs, include_cc_test):
    global KEEP_PROGRAMS, EXCLUDE_PROGRAMS, PACKAGED_PROGRAMS

    kept = {name for name in prog_names if modes[name] in ("keep", "pkg")}
    excluded = {name for name in prog_names if modes[name] == "skip"}
    pkgs = {name for name in prog_names if modes[name] == "pkg"}

    KEEP_PROGRAMS = kept if excluded else None
    EXCLUDE_PROGRAMS = excluded
    PACKAGED_PROGRAMS = pkgs
    return no_default_pkgs, include_cc_test


def _run_text_menu(prog_names, modes, no_default_pkgs, include_cc_test):
    print("\n=== WindogeOS Menuconfig (Text Mode) ===")
    print("Modes: [K] Keep (/programs/<name>)  [P] Package (/programs/<name>.pkg)  [S] Skip")
    while True:
        print("\nOptions:")
        for idx, name in enumerate(prog_names, start=1):
            m = modes[name]
            badge = "[K]" if m == "keep" else ("[P]" if m == "pkg" else "[ ]")
            print(f"  {idx:2d}. {badge} {name:<14} ({m})")
        print(f"   d. [{'X' if no_default_pkgs else ' '}] --no-default-packages")
        print(f"   t. [{'X' if include_cc_test else ' '}] --include-cc-test")
        print("   a. Keep all   n. Skip all   w. Save & Build   q. Quit")

        choice = input("\nSelect number to cycle mode, or letter command: ").strip().lower()
        if choice == "q":
            return None
        if choice == "w":
            return _finalize_menu_selection(prog_names, modes, no_default_pkgs, include_cc_test)
        if choice == "d":
            no_default_pkgs = not no_default_pkgs
        elif choice == "t":
            include_cc_test = not include_cc_test
        elif choice == "a":
            for name in prog_names:
                modes[name] = "pkg" if name in PACKAGED_PROGRAMS else "keep"
        elif choice == "n":
            for name in prog_names:
                modes[name] = "skip"
        elif choice.isdigit():
            idx = int(choice) - 1
            if 0 <= idx < len(prog_names):
                name = prog_names[idx]
                modes[name] = _cycle_mode(modes[name])


def run_menuconfig(initial_no_default_pkgs=False, initial_include_cc_test=False):
    prog_names = discover_program_names()
    modes = _initial_program_modes()

    if not sys.stdin.isatty() or not sys.stdout.isatty():
        return _run_text_menu(prog_names, modes, initial_no_default_pkgs, initial_include_cc_test)

    state = {
        "no_default_pkgs": bool(initial_no_default_pkgs),
        "include_cc_test": bool(initial_include_cc_test),
        "saved": False,
    }

    def curses_ui(stdscr):
        curses.curs_set(0)
        stdscr.keypad(True)
        try:
            curses.start_color()
            curses.use_default_colors()
            curses.init_pair(1, curses.COLOR_BLACK, curses.COLOR_CYAN)
            curses.init_pair(2, curses.COLOR_GREEN, -1)
            curses.init_pair(3, curses.COLOR_YELLOW, -1)
            curses.init_pair(4, curses.COLOR_RED, -1)
        except curses.error:
            pass

        total_rows = len(prog_names) + 2  # programs + 2 boolean flags
        cursor = 0
        scroll = 0

        while True:
            stdscr.erase()
            height, width = stdscr.getmaxyx()

            header = f" WindogeOS Menuconfig ({architecture} / {firmware_mode}) "
            stdscr.addnstr(0, 0, header.ljust(max(1, width - 1)), width - 1, curses.A_REVERSE)
            help_line = "Up/Down: Move | Space/Enter: Cycle [K]eep/[P]kg/[ ]Skip | A: Keep All | N: Skip All | S: Save & Build | Q: Quit"
            stdscr.addnstr(1, 0, help_line, width - 1)
            stdscr.hline(2, 0, "-", max(1, width - 1))

            list_top = 3
            list_height = max(1, height - 6)
            if cursor < scroll:
                scroll = cursor
            elif cursor >= scroll + list_height:
                scroll = cursor - list_height + 1

            for row_idx in range(scroll, min(total_rows, scroll + list_height)):
                screen_y = list_top + (row_idx - scroll)
                is_selected = (row_idx == cursor)
                attr = curses.color_pair(1) | curses.A_BOLD if is_selected else curses.A_NORMAL

                if row_idx < len(prog_names):
                    name = prog_names[row_idx]
                    m = modes[name]
                    if m == "keep":
                        tag = "[K]"
                        desc = "Keep binary (/programs/<name>)"
                        c_attr = curses.color_pair(2) if not is_selected else attr
                    elif m == "pkg":
                        tag = "[P]"
                        desc = "Package as .pkg (/programs/<name>.pkg)"
                        c_attr = curses.color_pair(3) if not is_selected else attr
                    else:
                        tag = "[ ]"
                        desc = "Skip / exclude"
                        c_attr = curses.color_pair(4) if not is_selected else attr

                    line = f" {tag} {name:<14} {desc}"
                    stdscr.addnstr(screen_y, 0, line.ljust(max(1, width - 1)), width - 1, c_attr)
                elif row_idx == len(prog_names):
                    chk = "[X]" if state["no_default_pkgs"] else "[ ]"
                    line = f" {chk} {'no-default-packages':<14} Do not auto-package vi, spreadsheet, archive"
                    stdscr.addnstr(screen_y, 0, line.ljust(max(1, width - 1)), width - 1, attr)
                else:
                    chk = "[X]" if state["include_cc_test"] else "[ ]"
                    line = f" {chk} {'include-cc-test':<14} Include tests/cc-smoke.c in /users/"
                    stdscr.addnstr(screen_y, 0, line.ljust(max(1, width - 1)), width - 1, attr)

            kept_cnt = sum(1 for n in prog_names if modes[n] == "keep")
            pkg_cnt = sum(1 for n in prog_names if modes[n] == "pkg")
            skip_cnt = sum(1 for n in prog_names if modes[n] == "skip")
            status_line = f" Keep: {kept_cnt} | Pkg (.pkg): {pkg_cnt} | Skip: {skip_cnt} "
            stdscr.hline(max(3, height - 2), 0, "-", max(1, width - 1))
            stdscr.addnstr(max(4, height - 1), 0, status_line, width - 1, curses.A_BOLD)

            stdscr.refresh()
            key = stdscr.getch()

            if key in (ord("q"), ord("Q")):
                state["saved"] = False
                return
            if key in (ord("s"), ord("S")):
                state["saved"] = True
                return
            if key in (curses.KEY_UP, ord("k")):
                cursor = (cursor - 1) % total_rows
            elif key in (curses.KEY_DOWN, ord("j")):
                cursor = (cursor + 1) % total_rows
            elif key in (ord(" "), 10, 13, curses.KEY_ENTER):
                if cursor < len(prog_names):
                    name = prog_names[cursor]
                    modes[name] = _cycle_mode(modes[name])
                elif cursor == len(prog_names):
                    state["no_default_pkgs"] = not state["no_default_pkgs"]
                else:
                    state["include_cc_test"] = not state["include_cc_test"]
            elif key in (ord("a"), ord("A")):
                for name in prog_names:
                    modes[name] = "pkg" if name in PACKAGED_PROGRAMS else "keep"
            elif key in (ord("n"), ord("N")):
                for name in prog_names:
                    modes[name] = "skip"

    try:
        curses.wrapper(curses_ui)
    except curses.error:
        return _run_text_menu(prog_names, modes, initial_no_default_pkgs, initial_include_cc_test)

    if not state["saved"]:
        return None
    return _finalize_menu_selection(
        prog_names, modes, state["no_default_pkgs"], state["include_cc_test"]
    )


def add_filter_arguments(target_parser):
    target_parser.add_argument(
        "--menu",
        action="store_true",
        help="Launch an interactive Linux menuconfig-style TUI to select kept and packaged programs."
    )
    target_parser.add_argument(
        "--keep",
        action="append",
        default=[],
        metavar="PROG[,PROG...]",
        help="Only keep/compile the specified program names (repeatable or comma-separated)."
    )
    target_parser.add_argument(
        "--exclude",
        action="append",
        default=[],
        metavar="PROG[,PROG...]",
        help="Exclude specific program names from compilation and image (repeatable or comma-separated)."
    )
    target_parser.add_argument(
        "--packages",
        action="append",
        default=[],
        metavar="PROG[,PROG...]",
        help="Emit these program names as .pkg in /programs/<name>.pkg (repeatable or comma-separated)."
    )
    target_parser.add_argument(
        "--no-default-packages",
        action="store_true",
        help="Do not automatically mark vi, spreadsheet, and archive as .pkg."
    )
    target_parser.add_argument(
        "--include-cc-test",
        action="store_true",
        help="Include tests/cc-smoke.c in /users/cc-smoke.c."
    )


def build_arg_parser():
    parser = argparse.ArgumentParser(
        description="Build and run WindogeOS",
        epilog="Set ARCH and FIRMWARE environment variables to select a target, "
               "for example: ARCH=x86_64 FIRMWARE=UEFI python3 compile.py build",
    )
    add_filter_arguments(parser)

    subparsers = parser.add_subparsers(dest="action")
    for name, kwargs in [
        ("build", {"aliases": ["all", "all-img"], "help": "build the disk image"}),
        ("run", {"aliases": ["run-img"], "help": "build and run the disk image"}),
        ("test-cc", {"help": "build and run the C compiler smoke test"}),
        ("test-net", {"help": "build and run the network test"}),
        ("clean", {"help": "remove generated build artifacts"}),
        ("status", {"help": "show the active target and generated files"}),
    ]:
        sub = subparsers.add_parser(name, **kwargs)
        add_filter_arguments(sub)

    return parser


def main(argv=None):
    global architecture, firmware_mode

    parser = build_arg_parser()
    args = parser.parse_args(argv)

    merged_args = argparse.Namespace(
        menu=bool(getattr(args, "menu", False)),
        keep=(parser.get_default("keep") or []) + (args.keep or []),
        exclude=(parser.get_default("exclude") or []) + (args.exclude or []),
        packages=(parser.get_default("packages") or []) + (args.packages or []),
        no_default_packages=bool(getattr(args, "no_default_packages", False)),
        include_cc_test=bool(getattr(args, "include_cc_test", False)),
    )
    apply_program_filters(merged_args)

    include_cc_test = merged_args.include_cc_test
    if merged_args.menu:
        menu_res = run_menuconfig(
            initial_no_default_pkgs=merged_args.no_default_packages,
            initial_include_cc_test=include_cc_test,
        )
        if menu_res is None:
            print("[MENU] Cancelled without building.")
            return 0
        _, include_cc_test = menu_res

    requested_action = args.action or "build"

    if requested_action in ["build", "all", "all-img"]:
        generate_hdd_image(include_cc_test=include_cc_test)
    elif requested_action in ["run", "run-img"]:
        execute_qemu_hdd()
    elif requested_action == "test-cc":
        generate_hdd_image(include_cc_test=True)
        execute_qemu_hdd(
            test_commands=[
                "/programs/cc /users/cc-smoke.c -o /users/cc-smoke",
                "/users/cc-smoke",
            ],
            expected_output="CC_SMOKE_OK: OK 42",
            timeout_seconds=90,
        )
    elif requested_action == "test-net":
        generate_hdd_image(include_cc_test=include_cc_test)
        execute_qemu_hdd(
            test_commands=["/programs/nettest"],
            expected_output="NET_TEST_OK",
            timeout_seconds=120,
        )
    elif requested_action == "clean":
        clean_build_artifacts()
    elif requested_action == "status":
        image_path = f"{boot_image_config['name']}.img"
        kernel_path = "kernel.elf"
        print(f"Target: {architecture}")
        print(f"Firmware: {firmware_mode}")
        print(f"Kernel: {'present' if os.path.isfile(kernel_path) else 'missing'}")
        print(f"Disk image: {'present' if os.path.isfile(image_path) else 'missing'} "
              f"({image_path})")
        print(f"Keep filter: {sorted(KEEP_PROGRAMS) if KEEP_PROGRAMS is not None else 'ALL'}")
        print(f"Exclude filter: {sorted(EXCLUDE_PROGRAMS) if EXCLUDE_PROGRAMS else 'NONE'}")
        print(f"Packages (.pkg): {sorted(PACKAGED_PROGRAMS) if PACKAGED_PROGRAMS else 'NONE'}")

    return 0


if __name__ == "__main__":
    sys.exit(main())