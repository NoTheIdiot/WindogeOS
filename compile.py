#!/usr/bin/env python3
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path

image_name = "WindogeOS-x86_64"
nvme_img_default = Path(f"{image_name}-nvme.img")
usb_img_default = Path("usb.img")
kernel_dir = Path("kernel")
user_dir = Path("user")
programs_dir = Path("programs")
library_dir = Path("library")
libc_dir = library_dir / "libc"
source_dirs = [kernel_dir]
linkers_dir = Path("linkers")
default_linker_script = linkers_dir / "linker.ld"
user_linker_script = linkers_dir / "user.ld"
kernel_bin = Path("kernel/bin/kernel")
obj_dir = Path("kernel/obj")
user_bin_dir = Path("user/bin")
user_obj_dir = Path("user/obj")
programs_bin_dir = programs_dir / "bin"
programs_obj_dir = programs_dir / "obj"
library_obj_dir = library_dir / "obj"
libc_archive = library_obj_dir / "libc.a"
limine_conf = Path("limine.conf")

binaries_dir = Path("binaries")
limine_bin = binaries_dir / "limine-binary"
limine_bios_files = ["limine-bios.sys"]
ovmf_fd = binaries_dir / "ovmf-code-x86_64.fd"

cc = "clang"
nasm = "nasm"
ld = "ld.lld"
ar = shutil.which("llvm-ar") or shutil.which("ar") or "llvm-ar"
arch_target = "x86_64-unknown-none-elf"

cflags = [
    f"--target={arch_target}",
    "-std=gnu11",
    "-O2",
    "-g",
    "-Wall",
    "-Wextra",
    "-pipe",
    "-ffreestanding",
    "-fno-stack-protector",
    "-fno-stack-check",
    "-fno-lto",
    "-fno-PIC",
    "-m64",
    "-Ikernel/headers",
    "-march=x86-64",
    "-msse2",
    "-mno-80387",
    "-mno-mmx",
    "-mno-red-zone",
    "-mcmodel=kernel",
    *[f"-I{d}" for d in source_dirs],
    f"-I{binaries_dir}",
]

user_cflags = [
    f"--target={arch_target}",
    "-std=gnu11",
    "-O2",
    "-g",
    "-Wall",
    "-Wextra",
    "-pipe",
    "-ffreestanding",
    "-fno-stack-protector",
    "-fno-stack-check",
    "-fno-lto",
    "-fno-PIC",
    "-m64",
    "-march=x86-64",
    "-msse2",
    "-mno-80387",
    "-mno-mmx",
    "-mcmodel=small",
    f"-I{library_dir}",
    f"-I{libc_dir}",
    f"-I{libc_dir}/include",
    f"-I{programs_dir}",
    f"-I{user_dir}",
    f"-I{user_dir}/headers",
    "-Ikernel/headers",
]

nasm_flags = [
    "-f", "elf64",
    "-g",
    "-F", "dwarf",
    "-Ikernel/headers/",
    *[f"-I{d}/" for d in source_dirs],
    f"-I{binaries_dir}/",
]

user_nasm_flags = [
    "-f", "elf64",
    "-g",
    "-F", "dwarf",
    f"-I{library_dir}/",
    f"-I{libc_dir}/",
    f"-I{libc_dir}/include/",
    f"-I{programs_dir}/",
    f"-I{user_dir}/",
    f"-I{user_dir}/headers/",
]

img_size_mib = 32
img_heads = 64
img_sectors_per_track = 32
img_cylinder_sectors = img_heads * img_sectors_per_track

boot_part_start = 2048
boot_part_sectors = 2048
boot_part_end = boot_part_start + boot_part_sectors - 1  # 4095
boot_part_offset = boot_part_start * 512

exfat_part_start = 4096
total_sectors = (img_size_mib * 1024 * 1024) // 512
exfat_part_sectors = total_sectors - 34 - exfat_part_start
exfat_part_end = exfat_part_start + exfat_part_sectors - 1
exfat_part_offset = exfat_part_start * 512

qemu_machine = ["-M", "q35,pcspk-audiodev=snd0"]
qemu_cpu = []
qemu_devices = [
    "-device", "qemu-xhci",
    "-device", "usb-kbd",
    "-device", "usb-mouse",
]
qemu_extra = [
    "-audiodev", "sdl,id=snd0",
    "-m", "6M",
    "-serial", "stdio",
    "-d", "cpu_reset,guest_errors",
    "-D", "qemu.log",
    "-no-reboot",
]

qemu_flags = qemu_machine + qemu_cpu + qemu_devices + qemu_extra
qemu_uefi_fw = [
    "-drive",
    f"if=pflash,unit=0,format=raw,file={ovmf_fd},readonly=on",
]


def ensure_nvme_disk(nvme_disk: Path | None, size_mib: int = 16) -> Path:
    target = nvme_disk if nvme_disk else nvme_img_default
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        with open(target, "wb") as f:
            f.truncate(size_mib * 1024 * 1024)
    return target


def nvme_qemu_args(nvme_disk: Path | None) -> list[str]:
    drive_file = ensure_nvme_disk(nvme_disk)
    return [
        "-drive", f"id=nvme0,file={drive_file},if=none,format=raw",
        "-device", "nvme,drive=nvme0,serial=deadbeef",
    ]


def ensure_usb_disk(usb_disk: Path | None, size_mib: int = 16) -> Path:
    target = usb_disk if usb_disk else usb_img_default
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        with open(target, "wb") as f:
            f.truncate(size_mib * 1024 * 1024)
    return target


def usb_qemu_args(usb_disk: Path | None) -> list[str]:
    drive_file = ensure_usb_disk(usb_disk)
    return [
        "-drive", f"id=usb0,file={drive_file},if=none,format=raw",
        "-device", "usb-storage,drive=usb0",
    ]


def run(cmd, cwd=None, extra_path=None):
    env = os.environ.copy()
    if extra_path:
        env["PATH"] = f"{env.get('PATH', '')}:{extra_path}"
    print(f"+ {' '.join(cmd)}")
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def require_file(path: Path, label: str):
    if not path.is_file():
        sys.exit(f"error: {label} not found at {path}")
    return path


def ensure_ovmf():
    return require_file(ovmf_fd, "OVMF firmware")


def get_limine_bins():
    require_file(limine_bin, "limine binary")
    return {
        name: require_file(binaries_dir / name, f"limine file ({name})")
        for name in limine_bios_files
    }


def resolve_linker_script(linker_arg: str | None) -> Path:
    if linker_arg:
        candidate = Path(linker_arg)
        if candidate.is_file():
            return candidate
        in_linkers = linkers_dir / linker_arg
        if in_linkers.is_file():
            return in_linkers
        sys.exit(f"error: linker script not found: {linker_arg} (checked {candidate} and {in_linkers})")

    if default_linker_script.is_file():
        return default_linker_script

    scripts = sorted(linkers_dir.glob("*.ld")) if linkers_dir.is_dir() else []
    if len(scripts) == 1:
        return scripts[0]

    sys.exit(f"error: linker script not found at {default_linker_script}")


def collect_sources(extensions, dirs=None, exclude_dirs=None):
    excluded = {d.resolve() for d in (exclude_dirs or []) if d.exists()}
    found = []
    for src_dir in (dirs if dirs is not None else source_dirs):
        if not src_dir.exists():
            continue
        for ext in extensions:
            for p in src_dir.rglob(f"*.{ext}"):
                if any(ex == p.resolve() or ex in p.resolve().parents for ex in excluded):
                    continue
                found.append(p)
    return sorted(set(found))


def compile_source_list(sources, target_obj_dir: Path, c_flags, asm_flags, always_rebuild: bool = True):
    objects = []
    for src in sources:
        if src.suffix == ".c":
            obj = target_obj_dir / src.with_suffix(".c.o")
            obj.parent.mkdir(parents=True, exist_ok=True)
            if always_rebuild or not obj.exists() or src.stat().st_mtime > obj.stat().st_mtime:
                run([cc, *c_flags, "-c", str(src), "-o", str(obj)])
            objects.append(obj)
        elif src.suffix == ".S":
            obj = target_obj_dir / src.with_suffix(".S.o")
            obj.parent.mkdir(parents=True, exist_ok=True)
            if always_rebuild or not obj.exists() or src.stat().st_mtime > obj.stat().st_mtime:
                run([cc, *c_flags, "-c", str(src), "-o", str(obj)])
            objects.append(obj)
        elif src.suffix == ".asm":
            obj = target_obj_dir / src.with_suffix(".asm.o")
            obj.parent.mkdir(parents=True, exist_ok=True)
            if always_rebuild or not obj.exists() or src.stat().st_mtime > obj.stat().st_mtime:
                run([nasm, *asm_flags, str(src), "-o", str(obj)])
            objects.append(obj)
    return objects


def build_libc(always_rebuild: bool = True) -> tuple[Path, list[Path]]:
    libc_src_root = libc_dir if libc_dir.is_dir() else library_dir
    if not libc_src_root.is_dir():
        sys.exit(f"error: library directory not found at {library_dir}")

    libc_sources = collect_sources(
        ["c", "S", "asm"],
        dirs=[libc_src_root],
        exclude_dirs=[library_obj_dir],
    )
    if not libc_sources:
        sys.exit(f"error: no libc source files found in {libc_src_root}")

    library_obj_dir.mkdir(parents=True, exist_ok=True)
    libc_objs = compile_source_list(
        libc_sources,
        library_obj_dir,
        user_cflags,
        user_nasm_flags,
        always_rebuild=always_rebuild,
    )

    needs_archive = (
        always_rebuild
        or not libc_archive.exists()
        or any(o.stat().st_mtime > libc_archive.stat().st_mtime for o in libc_objs)
    )
    if needs_archive:
        libc_archive.unlink(missing_ok=True)
        run([ar, "rcs", str(libc_archive), *[str(o) for o in libc_objs]])

    return libc_archive, libc_objs


def build_kernel(linker_script: Path, always_rebuild: bool = True):
    get_limine_bins()

    missing_dirs = [str(d) for d in source_dirs if not d.exists()]
    if missing_dirs:
        sys.exit(f"error: source directory not found: {', '.join(missing_dirs)}")
    require_file(linker_script, "linker script")

    c_files = collect_sources(["c"])
    s_files = collect_sources(["S"])
    asm_files = collect_sources(["asm"])
    if not c_files and not s_files and not asm_files:
        sys.exit(f"error: no source files found in {', '.join(str(d) for d in source_dirs)}")

    if always_rebuild:
        shutil.rmtree(obj_dir, ignore_errors=True)
        kernel_bin.unlink(missing_ok=True)

    obj_dir.mkdir(parents=True, exist_ok=True)
    kernel_bin.parent.mkdir(parents=True, exist_ok=True)

    objects = compile_source_list(
        c_files + s_files + asm_files,
        obj_dir,
        cflags,
        nasm_flags,
        always_rebuild=always_rebuild,
    )

    ldflags = [
        "-m", "elf_x86_64",
        "-nostdlib",
        "-static",
        "-z", "max-page-size=0x1000",
        "-T", str(linker_script),
    ]

    needs_link = (
        always_rebuild
        or not kernel_bin.exists()
        or linker_script.stat().st_mtime > kernel_bin.stat().st_mtime
        or any(obj.stat().st_mtime > kernel_bin.stat().st_mtime for obj in objects)
    )
    if needs_link:
        run([ld, *ldflags, *[str(o) for o in objects], "-o", str(kernel_bin)])

    return kernel_bin


def build_user_programs(always_rebuild: bool = True) -> list[Path]:
    built_bins: list[Path] = []

    if always_rebuild:
        shutil.rmtree(library_obj_dir, ignore_errors=True)
        shutil.rmtree(programs_obj_dir, ignore_errors=True)
        shutil.rmtree(programs_bin_dir, ignore_errors=True)
        shutil.rmtree(user_obj_dir, ignore_errors=True)
        shutil.rmtree(user_bin_dir, ignore_errors=True)

    user_ldflags = [
        "-m", "elf_x86_64",
        "-nostdlib",
        "-static",
        "-z", "max-page-size=0x1000",
    ]
    if user_linker_script.is_file():
        user_ldflags.extend(["-T", str(user_linker_script)])
    else:
        user_ldflags.extend(["--image-base=0x400000"])

    libc_archive_path: Path | None = None
    libc_objs: list[Path] = []
    if library_dir.is_dir():
        libc_archive_path, libc_objs = build_libc(always_rebuild=always_rebuild)

    if programs_dir.is_dir():
        if libc_archive_path is None:
            libc_archive_path, libc_objs = build_libc(always_rebuild=always_rebuild)

        ignored_program_entries = {"bin", "obj", "include", "headers"}
        programs: list[tuple[str, list[Path]]] = []

        for entry in sorted(programs_dir.iterdir()):
            if entry.name in ignored_program_entries or entry.name.startswith("."):
                continue
            if entry.is_file() and entry.suffix in (".c", ".S", ".asm"):
                programs.append((entry.stem, [entry]))
            elif entry.is_dir():
                srcs = collect_sources(["c", "S", "asm"], dirs=[entry])
                if srcs:
                    programs.append((entry.name, srcs))

        if programs:
            programs_obj_dir.mkdir(parents=True, exist_ok=True)
            programs_bin_dir.mkdir(parents=True, exist_ok=True)

            for prog_name, prog_srcs in programs:
                prog_objs = compile_source_list(
                    prog_srcs,
                    programs_obj_dir,
                    user_cflags,
                    user_nasm_flags,
                    always_rebuild=always_rebuild,
                )
                out_bin = programs_bin_dir / f"{prog_name}.elf"
                deps = prog_objs + libc_objs + [libc_archive_path]

                needs_link = (
                    always_rebuild
                    or not out_bin.exists()
                    or (user_linker_script.is_file() and user_linker_script.stat().st_mtime > out_bin.stat().st_mtime)
                    or any(d.stat().st_mtime > out_bin.stat().st_mtime for d in deps)
                )
                if needs_link:
                    run(
                        [
                            ld,
                            *user_ldflags,
                            *[str(o) for o in prog_objs],
                            "--whole-archive",
                            str(libc_archive_path),
                            "--no-whole-archive",
                            "-o",
                            str(out_bin),
                        ]
                    )

                built_bins.append(out_bin)

    if user_dir.exists():
        ignored_user_dirs = {"bin", "obj", "headers", "lib", "include"}
        user_progs: list[tuple[str, list[Path]]] = []

        shared_sources = collect_sources(["c", "S", "asm"], dirs=[user_dir / "lib"])
        for entry in sorted(user_dir.iterdir()):
            if entry.name in ignored_user_dirs or entry.name.startswith("."):
                continue
            if entry.is_file() and entry.suffix == ".c":
                user_progs.append((entry.stem, [entry]))
            elif entry.is_dir():
                srcs = collect_sources(["c", "S", "asm"], dirs=[entry])
                if srcs:
                    user_progs.append((entry.name, srcs))

        if user_progs:
            user_obj_dir.mkdir(parents=True, exist_ok=True)
            user_bin_dir.mkdir(parents=True, exist_ok=True)
            shared_objs = compile_source_list(
                shared_sources,
                user_obj_dir,
                user_cflags,
                user_nasm_flags,
                always_rebuild=always_rebuild,
            )
            extra_libc = [str(libc_archive_path)] if libc_archive_path and libc_archive_path.exists() else []
            for prog_name, prog_srcs in user_progs:
                prog_objs = compile_source_list(
                    prog_srcs,
                    user_obj_dir,
                    user_cflags,
                    user_nasm_flags,
                    always_rebuild=always_rebuild,
                )
                all_objs = shared_objs + prog_objs
                out_bin = user_bin_dir / f"{prog_name}.elf"
                needs_link = (
                    always_rebuild
                    or not out_bin.exists()
                    or (user_linker_script.is_file() and user_linker_script.stat().st_mtime > out_bin.stat().st_mtime)
                    or any(obj.stat().st_mtime > out_bin.stat().st_mtime for obj in all_objs)
                )
                if needs_link:
                    run([ld, *user_ldflags, *[str(o) for o in all_objs], *extra_libc, "-o", str(out_bin)])
                built_bins.append(out_bin)

    return built_bins


def _exfat_name_hash(name: str) -> int:
    up = name.upper().encode("utf-16-le")
    h = 0
    for b in up:
        h = ((h << 15) | (h >> 1)) & 0xFFFF
        h = (h + b) & 0xFFFF
    return h


def _exfat_entry_checksum(entries_bytes: bytes) -> int:
    checksum = 0
    for i, b in enumerate(entries_bytes):
        if i in (2, 3):
            continue
        checksum = ((checksum << 15) | (checksum >> 1)) & 0xFFFF
        checksum = (checksum + b) & 0xFFFF
    return checksum


def copy_files_with_tools(exfat_img: Path, files: list[Path]) -> bool:
    if not files:
        return True

    if os.geteuid() != 0 or shutil.which("mount") is None:
        return False

    with tempfile.TemporaryDirectory(prefix="windoge_exfat_") as mnt_str:
        mnt = Path(mnt_str)
        mounted = False
        try:
            run(["mount", "-t", "exfat", "-o", "loop", str(exfat_img), str(mnt)])
            mounted = True
            for f in files:
                shutil.copy2(f, mnt / f.name)
            run(["sync"])
            return True
        except subprocess.CalledProcessError:
            return False
        finally:
            if mounted:
                subprocess.run(["umount", str(mnt)], check=False)


def inject_files_into_exfat(exfat_img: Path, files: list[Path]):
    if not files:
        return

    if copy_files_with_tools(exfat_img, files):
        return

    data = bytearray(exfat_img.read_bytes())
    if data[3:11] != b"EXFAT   ":
        sys.exit("error: partition image does not have an exFAT boot sector")

    bytes_per_sector = 1 << data[108]
    sectors_per_cluster = 1 << data[109]
    cluster_size = bytes_per_sector * sectors_per_cluster
    fat_offset = struct.unpack_from("<I", data, 80)[0] * bytes_per_sector
    cluster_heap_offset = struct.unpack_from("<I", data, 88)[0] * bytes_per_sector
    root_cluster = struct.unpack_from("<I", data, 96)[0]

    def cluster_to_offset(c: int) -> int:
        return cluster_heap_offset + (c - 2) * cluster_size

    def write_fat(c: int, val: int):
        struct.pack_into("<I", data, fat_offset + c * 4, val)

    root_off = cluster_to_offset(root_cluster)
    bitmap_cluster = None
    for off in range(root_off, root_off + cluster_size, 32):
        etype = data[off]
        if etype == 0x00:
            break
        if etype == 0x81:
            bitmap_cluster = struct.unpack_from("<I", data, off + 20)[0]
            break

    if bitmap_cluster is None:
        sys.exit("error: could not find exFAT allocation bitmap in root directory")

    bitmap_off = cluster_to_offset(bitmap_cluster)

    def alloc_cluster() -> int:
        c = 2
        while True:
            byte_idx = (c - 2) // 8
            bit_idx = (c - 2) % 8
            if bitmap_off + byte_idx >= cluster_heap_offset + ((len(data) - cluster_heap_offset) // cluster_size) * cluster_size:
                break
            if not (data[bitmap_off + byte_idx] & (1 << bit_idx)):
                data[bitmap_off + byte_idx] |= (1 << bit_idx)
                write_fat(c, 0xFFFFFFFF)
                return c
            c += 1
        sys.exit("error: exFAT volume out of free clusters")

    root_slots = bytearray(data[root_off : root_off + cluster_size])
    free_idx = 0
    while free_idx < len(root_slots) and root_slots[free_idx] != 0x00:
        free_idx += 32

    for f in files:
        name = f.name
        if len(name) > 255:
            sys.exit(f"error: filename too long for exFAT: {name}")
        raw = f.read_bytes()
        clusters_needed = max(1, (len(raw) + cluster_size - 1) // cluster_size)
        allocated = []
        for _ in range(clusters_needed):
            allocated.append(alloc_cluster())
        for i in range(len(allocated) - 1):
            write_fat(allocated[i], allocated[i + 1])

        for idx, c in enumerate(allocated):
            start = idx * cluster_size
            chunk = raw[start : start + cluster_size]
            coff = cluster_to_offset(c)
            data[coff : coff + len(chunk)] = chunk
            if len(chunk) < cluster_size:
                data[coff + len(chunk) : coff + cluster_size] = b"\x00" * (cluster_size - len(chunk))

        name_chunks = (len(name) + 14) // 15
        secondary_count = 1 + name_chunks
        set_bytes = bytearray()

        file_entry = bytearray(32)
        file_entry[0] = 0x85
        file_entry[1] = secondary_count
        struct.pack_into("<H", file_entry, 4, 0x0020)

        stream_entry = bytearray(32)
        stream_entry[0] = 0xC0
        stream_entry[1] = 0x01
        stream_entry[3] = len(name)
        struct.pack_into("<H", stream_entry, 4, _exfat_name_hash(name))
        struct.pack_into("<Q", stream_entry, 8, len(raw))
        struct.pack_into("<I", stream_entry, 20, allocated[0])
        struct.pack_into("<Q", stream_entry, 24, len(raw))

        name_entries = bytearray()
        for n_i in range(name_chunks):
            ne = bytearray(32)
            ne[0] = 0xC1
            part = name[n_i * 15 : (n_i + 1) * 15].encode("utf-16-le")
            ne[2 : 2 + len(part)] = part
            name_entries.extend(ne)

        set_bytes.extend(file_entry + stream_entry + name_entries)
        csum = _exfat_entry_checksum(set_bytes)
        struct.pack_into("<H", set_bytes, 2, csum)

        needed = len(set_bytes) + 32
        if free_idx + needed > len(root_slots):
            sys.exit("error: root directory full in exFAT image")

        root_slots[free_idx : free_idx + len(set_bytes)] = set_bytes
        free_idx += len(set_bytes)
        root_slots[free_idx : free_idx + 32] = b"\x00" * 32

    data[root_off : root_off + cluster_size] = root_slots
    exfat_img.write_bytes(data)


def build_img(linker_script: Path, always_rebuild: bool = True):
    bins = get_limine_bins()
    kbin = build_kernel(linker_script, always_rebuild=always_rebuild)
    user_bins = build_user_programs(always_rebuild=always_rebuild)
    if not limine_conf.exists():
        sys.exit(f"error: {limine_conf} not found")

    img_path = Path(f"{image_name}.img")
    exfat_tmp = Path(f"{image_name}.exfat.tmp")

    try:
        img_path.unlink(missing_ok=True)
        with open(img_path, "wb") as f:
            f.truncate(img_size_mib * 1024 * 1024)

        run(
            [
                "sgdisk",
                str(img_path),
                "-n", f"1:{boot_part_start}:{boot_part_end}",
                "-t", "1:0700",
                "-n", f"2:{exfat_part_start}:{exfat_part_end}",
                "-t", "2:0700",
                "-m", "1",
            ],
            extra_path="/usr/sbin:/sbin",
        )
        run([str(limine_bin), "bios-install", str(img_path)])

        img_part = f"{img_path}@@{boot_part_offset}"
        run(
            [
                "mformat",
                "-i", img_part,
                "-T", str(boot_part_sectors),
                "-h", str(img_heads),
                "-s", str(img_sectors_per_track),
                "-c", "1",
                "::",
            ]
        )
        run(["mmd", "-i", img_part, "::/boot", "::/boot/limine"])
        run(["mcopy", "-i", img_part, str(kbin), "::/boot"])
        run(
            [
                "mcopy",
                "-i", img_part,
                str(limine_conf),
                str(bins["limine-bios.sys"]),
                "::/boot/limine",
            ]
        )

        exfat_tmp.unlink(missing_ok=True)
        with open(exfat_tmp, "wb") as f:
            f.truncate(exfat_part_sectors * 512)

        run(["mkfs.exfat", str(exfat_tmp)], extra_path="/usr/sbin:/sbin")
        inject_files_into_exfat(exfat_tmp, user_bins)

        with open(img_path, "r+b") as dst, open(exfat_tmp, "rb") as src:
            dst.seek(exfat_part_offset)
            shutil.copyfileobj(src, dst)
    finally:
        exfat_tmp.unlink(missing_ok=True)

    return img_path


def run_code_check() -> int:
    analyzer_cc = shutil.which(cc)
    if not analyzer_cc:
        sys.exit(f"error: {cc} not found in PATH")

    exclude_dirs = [
        obj_dir,
        kernel_bin.parent,
        user_obj_dir,
        user_bin_dir,
        programs_obj_dir,
        programs_bin_dir,
        library_obj_dir,
        binaries_dir,
        Path("out"),
        Path(".git"),
    ]

    targets: list[tuple[Path, list[str]]] = []
    if kernel_dir.exists():
        for src in collect_sources(["c"], dirs=[kernel_dir], exclude_dirs=exclude_dirs):
            targets.append((src, cflags))
    if library_dir.exists():
        for src in collect_sources(["c"], dirs=[library_dir], exclude_dirs=exclude_dirs):
            targets.append((src, user_cflags))
    if programs_dir.exists():
        for src in collect_sources(["c"], dirs=[programs_dir], exclude_dirs=exclude_dirs):
            targets.append((src, user_cflags))
    if user_dir.exists():
        for src in collect_sources(["c"], dirs=[user_dir], exclude_dirs=exclude_dirs):
            targets.append((src, user_cflags))

    if not targets:
        print("No C source files found for Clang Static Analyzer.")
        Path("warn.txt").write_text("", encoding="utf-8")
        return 0

    base_analyze_flags = [
        "--analyze",
        "-x", "c",
        "-Xclang", "-analyzer-output=text",
        "-Wno-unused-parameter",
        "-Wno-unused-variable",
        "-Wno-unused-function",
    ]
    skip_flags = {"-Wall", "-Wextra", "-g", "-pipe", "-O2"}

    header_re = re.compile(r"^.+?:\d+(?::\d+)?:\s+(error|warning|note):\s+.+$")
    dumps: list[tuple[str, str]] = []
    seen_dumps: set[tuple[str, str]] = set()

    print(f"Running Clang Static Analyzer across {len(targets)} C file(s):")
    with tempfile.TemporaryDirectory(prefix="windoge_clang_sa_") as tmp_dir:
        tmp_path = Path(tmp_dir)
        for idx, (src, group_flags) in enumerate(targets):
            filtered = [f for f in group_flags if f not in skip_flags]
            plist_out = tmp_path / f"report_{idx}.plist"
            cmd = [
                analyzer_cc,
                *filtered,
                *base_analyze_flags,
                "-o",
                str(plist_out),
                str(src),
            ]
            print(f"+ {' '.join(cmd)}")
            proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
            combined = f"{proc.stdout}\n{proc.stderr}"

            current_sev: str | None = None
            current_lines: list[str] = []

            def flush_block():
                nonlocal current_sev, current_lines
                if current_sev in ("error", "warning") and current_lines:
                    dump_text = "\n".join(current_lines).strip()
                    item = (current_sev, dump_text)
                    if dump_text and item not in seen_dumps:
                        seen_dumps.add(item)
                        dumps.append(item)
                current_sev = None
                current_lines = []

            for raw_line in combined.splitlines():
                line = raw_line.rstrip()
                m = header_re.match(line.strip())
                if m:
                    sev = m.group(1)
                    if sev in ("error", "warning"):
                        flush_block()
                        current_sev = sev
                        current_lines = [line]
                        continue
                    if sev == "note" and current_sev is not None:
                        current_lines.append(line)
                        continue
                if current_sev is not None:
                    current_lines.append(line)

            flush_block()

    formatted_dumps = [
        f"severity: {sev.upper()}\n{dump_text}\n"
        for sev, dump_text in dumps
    ]
    Path("warn.txt").write_text("\n".join(formatted_dumps), encoding="utf-8")

    err_count = sum(1 for sev, _ in dumps if sev == "error")
    warn_count = sum(1 for sev, _ in dumps if sev == "warning")

    err_penalty = min(Decimal("75.0"), Decimal(err_count) * Decimal("25.0"))
    warn_penalty = min(Decimal("35.0"), Decimal(warn_count) * Decimal("1.5"))
    raw_score = max(Decimal("0.0"), Decimal("100.0") - err_penalty - warn_penalty)
    score = raw_score.quantize(Decimal("0.1"), rounding=ROUND_HALF_UP)

    if score >= Decimal("95.0"):
        category = "Clean / Healthy (95.0-100.0)"
    elif score >= Decimal("75.0"):
        category = "Great / Alright (75.0-94.9)"
    elif score >= Decimal("55.0"):
        category = "Something is going on (55.0-74.9)"
    elif score >= Decimal("45.0"):
        category = "Needs a clean now (45.0-54.9)"
    elif score >= Decimal("25.0"):
        category = "Please fix (25.0-44.9)"
    else:
        category = "OH GOD CLEAN IT NOW (0.0-24.9)"

    print("\n=== code base checker of doom===")
    print(f"Score:    {score:.1f}/100.0")
    print(f"Category: {category}")
    print(f"Findings: error={err_count}, warning={warn_count} (total={len(dumps)})")
    print("Report:   warn.txt (severity + dump)")

    return 1 if err_count > 0 else 0


def clean(dist=False):
    shutil.rmtree(obj_dir, ignore_errors=True)
    shutil.rmtree(kernel_bin.parent, ignore_errors=True)
    shutil.rmtree(user_obj_dir, ignore_errors=True)
    shutil.rmtree(user_bin_dir, ignore_errors=True)
    shutil.rmtree(programs_obj_dir, ignore_errors=True)
    shutil.rmtree(programs_bin_dir, ignore_errors=True)
    shutil.rmtree(library_obj_dir, ignore_errors=True)
    Path(f"{image_name}.img").unlink(missing_ok=True)
    Path(f"{image_name}.exfat.tmp").unlink(missing_ok=True)
    nvme_img_default.unlink(missing_ok=True)
    usb_img_default.unlink(missing_ok=True)
    if dist:
        shutil.rmtree("out", ignore_errors=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "target",
        nargs="?",
        default="img",
        choices=["img", "kernel", "user", "run", "run-uefi", "clean", "distclean", "check"],
    )
    parser.add_argument(
        "--linker",
        default=None,
        help="Path or filename inside linkers/ for the linker script (default: linkers/linker.ld)",
    )
    parser.add_argument(
        "--nvme",
        action="store_true",
        help="Attach an NVMe controller/device in QEMU when running",
    )
    parser.add_argument(
        "--nvme-disk",
        type=Path,
        default=None,
        help="Optional raw disk image to attach as NVMe drive (defaults to WindogeOS-x86_64-nvme.img)",
    )
    parser.add_argument(
        "--usb",
        action="store_true",
        help="Attach a USB mass storage device in QEMU when running",
    )
    parser.add_argument(
        "--usb-disk",
        type=Path,
        default=None,
        help="Optional raw disk image to attach as USB drive (defaults to usb.img)",
    )
    args = parser.parse_args()
    img_path = Path(f"{image_name}.img")
    nvme_args = nvme_qemu_args(args.nvme_disk) if args.nvme else []
    usb_args = usb_qemu_args(args.usb_disk) if args.usb else []

    match args.target:
        case "kernel":
            linker_script = resolve_linker_script(args.linker)
            build_kernel(linker_script, always_rebuild=True)
        case "user":
            build_user_programs(always_rebuild=True)
        case "img":
            linker_script = resolve_linker_script(args.linker)
            build_img(linker_script, always_rebuild=True)
        case "run":
            require_file(img_path, "disk image")
            run([
                "qemu-system-x86_64",
                "-drive", f"id=disk,file={img_path},if=none,format=raw",
                "-device", "ide-hd,drive=disk,bus=ide.0",
            ] + qemu_flags + nvme_args + usb_args)
        case "run-uefi":
            ensure_ovmf()
            require_file(img_path, "disk image")
            run([
                "qemu-system-x86_64",
                "-drive", f"id=disk,file={img_path},if=none,format=raw",
                "-device", "ide-hd,drive=disk,bus=ide.0",
            ] + qemu_flags + qemu_uefi_fw + nvme_args + usb_args)
        case "clean":
            clean(dist=False)
        case "distclean":
            clean(dist=True)
        case "check":
            sys.exit(run_code_check())


if __name__ == "__main__":
    main()
