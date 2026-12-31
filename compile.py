#!/usr/bin/env python3
import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

image_name = "WindogeOS-x86_64"
nvme_img_default = Path(f"{image_name}-nvme.img")
usb_img_default = Path("usb.img")
kernel_dir = Path("kernel")
user_dir = Path("user")
user_system_dir = user_dir / "system"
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
system_bin_dir = user_system_dir / "bin"
system_obj_dir = user_system_dir / "obj"
programs_bin_dir = programs_dir / "bin"
programs_obj_dir = programs_dir / "obj"
library_obj_dir = library_dir / "obj"
libc_archive = library_obj_dir / "libc.a"
limine_conf = Path("limine.conf")

out_dir = Path("out")
rootfs_stage_dir = out_dir / "rootfs"

binaries_dir = Path("binaries")
limine_bin = binaries_dir / "limine-binary"
limine_bios_files = ["limine-bios.sys"]
ovmf_fd = binaries_dir / "ovmf-code-x86_64.fd"
mkfs_ext2_tool = shutil.which("mkfs.ext2") or shutil.which("mke2fs") or "mkfs.ext2"
debugfs_tool = shutil.which("debugfs") or "debugfs"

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
    f"-I{user_system_dir}",
    f"-I{user_system_dir}/headers",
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
    f"-I{user_system_dir}/",
    f"-I{user_system_dir}/headers/",
]

img_size_mib = 32
img_heads = 64
img_sectors_per_track = 32

bios_part_start = 2048
bios_part_sectors = 2048
bios_part_end = bios_part_start + bios_part_sectors - 1

boot_part_start = 4096
boot_part_sectors = 8192
boot_part_end = boot_part_start + boot_part_sectors - 1
boot_part_offset = boot_part_start * 512

data_part_start = 12288
total_sectors = (img_size_mib * 1024 * 1024) // 512
data_part_sectors = total_sectors - 34 - data_part_start
data_part_end = data_part_start + data_part_sectors - 1
data_part_offset = data_part_start * 512
ext2_block_size = 4096
data_part_blocks = (data_part_sectors * 512) // ext2_block_size

qemu_machine = ["-M", "q35,pcspk-audiodev=snd0"]
qemu_cpu = []
qemu_devices = [
    "-device", "qemu-xhci",
    "-device", "usb-kbd",
    "-device", "usb-mouse",
]
qemu_net_default = [
    "-netdev", "user,id=net0",
    "-device", "e1000e,netdev=net0",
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


def run(cmd):
    print("+ " + " ".join(str(x) for x in cmd))
    subprocess.run([str(x) for x in cmd], check=True)


def require_file(path: Path, label: str) -> Path:
    if not path.is_file():
        sys.exit(f"error: missing {label}: {path}")
    return path


def collect_files(root: Path, exts: tuple[str, ...]) -> list[Path]:
    if not root.exists():
        return []
    return sorted(p for p in root.rglob("*") if p.is_file() and p.suffix in exts)


def compile_files(files: list[Path], obj_out_dir: Path, c_opts: list[str], asm_opts: list[str]) -> list[Path]:
    objs = []
    for src in files:
        obj = obj_out_dir / f"{src.as_posix().lstrip('/')}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        if src.suffix in (".c", ".S"):
            run([cc, *c_opts, "-c", src, "-o", obj])
        elif src.suffix == ".asm":
            run([nasm, *asm_opts, src, "-o", obj])
        else:
            continue
        objs.append(obj)
    return objs


def resolve_linker(linker_arg: str | None) -> Path:
    if linker_arg:
        for candidate in (Path(linker_arg), linkers_dir / linker_arg):
            if candidate.is_file():
                return candidate
        sys.exit(f"error: linker script not found: {linker_arg}")
    if default_linker_script.is_file():
        return default_linker_script
    scripts = sorted(linkers_dir.glob("*.ld")) if linkers_dir.is_dir() else []
    if len(scripts) == 1:
        return scripts[0]
    sys.exit(f"error: linker script not found at {default_linker_script}")


def build_kernel(linker: Path) -> Path:
    require_file(linker, "linker script")
    srcs = []
    for d in source_dirs:
        srcs.extend(collect_files(d, (".c", ".S", ".asm")))
    if not srcs:
        sys.exit("error: no kernel sources found")

    shutil.rmtree(obj_dir, ignore_errors=True)
    kernel_bin.parent.mkdir(parents=True, exist_ok=True)
    objs = compile_files(srcs, obj_dir, cflags, nasm_flags)
    run([
        ld,
        "-m", "elf_x86_64",
        "-nostdlib",
        "-static",
        "-z", "max-page-size=0x1000",
        "-T", linker,
        *objs,
        "-o", kernel_bin,
    ])
    return kernel_bin


def build_libc() -> tuple[Path | None, list[Path]]:
    src_root = libc_dir if libc_dir.is_dir() else library_dir
    if not src_root.is_dir():
        return None, []
    srcs = [p for p in collect_files(src_root, (".c", ".S", ".asm")) if library_obj_dir not in p.parents]
    if not srcs:
        return None, []
    shutil.rmtree(library_obj_dir, ignore_errors=True)
    library_obj_dir.mkdir(parents=True, exist_ok=True)
    objs = compile_files(srcs, library_obj_dir, user_cflags, user_nasm_flags)
    run([ar, "rcs", libc_archive, *objs])
    return libc_archive, objs


def link_user_bin(objs: list[Path], out_bin: Path, libc_path: Path | None, whole_libc: bool):
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    cmd = [ld, "-m", "elf_x86_64", "-nostdlib", "-static", "-z", "max-page-size=0x1000"]
    if user_linker_script.is_file():
        cmd.extend(["-T", str(user_linker_script)])
    else:
        cmd.append("--image-base=0x400000")
    cmd.extend(str(o) for o in objs)
    if libc_path and libc_path.is_file():
        if whole_libc:
            cmd.extend(["--whole-archive", str(libc_path), "--no-whole-archive"])
        else:
            cmd.append(str(libc_path))
    cmd.extend(["-o", str(out_bin)])
    run(cmd)


def build_user() -> list[Path]:
    built: list[Path] = []
    for d in (programs_obj_dir, programs_bin_dir, user_obj_dir, user_bin_dir, system_obj_dir, system_bin_dir):
        shutil.rmtree(d, ignore_errors=True)

    libc_path, _ = build_libc()

    if programs_dir.is_dir():
        skip = {"bin", "obj", "include", "headers"}
        for entry in sorted(programs_dir.iterdir()):
            if entry.name in skip or entry.name.startswith("."):
                continue
            srcs = [entry] if entry.is_file() and entry.suffix in (".c", ".S", ".asm") else collect_files(entry, (".c", ".S", ".asm"))
            if srcs:
                objs = compile_files(srcs, programs_obj_dir, user_cflags, user_nasm_flags)
                out = programs_bin_dir / f"{entry.stem}.elf"
                link_user_bin(objs, out, libc_path, whole_libc=True)
                built.append(out)

    shared_objs = compile_files(collect_files(user_dir / "lib", (".c", ".S", ".asm")), user_obj_dir, user_cflags, user_nasm_flags) if user_dir.is_dir() else []

    if user_dir.is_dir():
        skip = {"bin", "obj", "headers", "lib", "include", "system"}
        for entry in sorted(user_dir.iterdir()):
            if entry.name in skip or entry.name.startswith("."):
                continue
            srcs = [entry] if entry.is_file() and entry.suffix in (".c", ".S", ".asm") else collect_files(entry, (".c", ".S", ".asm"))
            if srcs:
                objs = shared_objs + compile_files(srcs, user_obj_dir, user_cflags, user_nasm_flags)
                out = user_bin_dir / f"{entry.stem}.elf"
                link_user_bin(objs, out, libc_path, whole_libc=False)
                built.append(out)

    if user_system_dir.is_dir():
        skip = {"bin", "obj", "headers", "lib", "include"}
        sys_shared_objs = shared_objs + compile_files(collect_files(user_system_dir / "lib", (".c", ".S", ".asm")), system_obj_dir, user_cflags, user_nasm_flags)
        for entry in sorted(user_system_dir.iterdir()):
            if entry.name in skip or entry.name.startswith("."):
                continue
            srcs = [entry] if entry.is_file() and entry.suffix in (".c", ".S", ".asm") else collect_files(entry, (".c", ".S", ".asm"))
            if srcs:
                objs = sys_shared_objs + compile_files(srcs, system_obj_dir, user_cflags, user_nasm_flags)
                out = system_bin_dir / f"{entry.stem}.elf"
                link_user_bin(objs, out, libc_path, whole_libc=False)
                built.append(out)

    return built


def stage_rootfs(pack_dir: Path | None) -> Path:
    """Stage files into a temporary rootfs: user/system -> /system, user/ & ELFs -> /programs."""
    shutil.rmtree(rootfs_stage_dir, ignore_errors=True)
    target_programs = rootfs_stage_dir / "programs"
    target_system = rootfs_stage_dir / "system"
    target_programs.mkdir(parents=True, exist_ok=True)
    target_system.mkdir(parents=True, exist_ok=True)

    if pack_dir and pack_dir.is_dir():
        shutil.copytree(pack_dir, rootfs_stage_dir, dirs_exist_ok=True)
        target_programs.mkdir(parents=True, exist_ok=True)
        target_system.mkdir(parents=True, exist_ok=True)

    if user_system_dir.is_dir():
        skip = {"bin", "obj", "headers", "lib", "include"}
        src_exts = {".c", ".S", ".asm", ".h"}
        for entry in sorted(user_system_dir.iterdir()):
            if entry.name in skip or entry.name.startswith("."):
                continue
            if entry.is_file() and entry.suffix not in src_exts:
                shutil.copy2(entry, target_system / entry.name)
            elif entry.is_dir() and not collect_files(entry, (".c", ".S", ".asm")):
                shutil.copytree(entry, target_system / entry.name, dirs_exist_ok=True)

    if system_bin_dir.is_dir():
        for elf in sorted(system_bin_dir.iterdir()):
            if elf.is_file():
                shutil.copy2(elf, target_system / elf.name)

    if user_dir.is_dir():
        skip = {"bin", "obj", "headers", "lib", "include", "system"}
        for entry in sorted(user_dir.iterdir()):
            if entry.name in skip or entry.name.startswith("."):
                continue
            dest = target_programs / entry.name
            if entry.is_dir():
                shutil.copytree(entry, dest, dirs_exist_ok=True)
            elif entry.is_file():
                shutil.copy2(entry, dest)

    for bin_dir in (user_bin_dir, programs_bin_dir):
        if bin_dir.is_dir():
            for elf in sorted(bin_dir.iterdir()):
                if elf.is_file():
                    shutil.copy2(elf, target_programs / elf.name)

    return rootfs_stage_dir


def pack_ext2_partition(part_img: Path, staged_dir: Path, label: str, blocks: int):
    """Format part_img as ext2 and populate it from staged_dir using debugfs."""
    part_bytes = blocks * ext2_block_size
    with open(part_img, "wb") as f:
        f.truncate(part_bytes)

    run([
        mkfs_ext2_tool,
        "-F",
        "-r", "1",
        "-b", str(ext2_block_size),
        "-L", label[:16],
        str(part_img),
        str(blocks),
    ])

    script_lines: list[str] = []
    for item in sorted(staged_dir.rglob("*")):
        rel = item.relative_to(staged_dir).as_posix()
        ext2_path = f"/{rel}"
        if item.is_dir():
            script_lines.append(f'mkdir "{ext2_path}"')
        elif item.is_file():
            script_lines.append(f'write "{item}" "{ext2_path}"')

    if script_lines:
        with tempfile.NamedTemporaryFile("w", delete=False, suffix=".debugfs") as tf:
            tf.write("\n".join(script_lines) + "\n")
            script_path = Path(tf.name)
        try:
            run([debugfs_tool, "-w", "-f", str(script_path), str(part_img)])
        finally:
            script_path.unlink(missing_ok=True)


def inject_partition(img_path: Path, part_img: Path, offset: int):
    part_data = part_img.read_bytes()
    with open(img_path, "r+b") as f:
        f.seek(offset)
        f.write(part_data)


def build_img(linker: Path, label: str = "WINDOGE", pack_dir: Path | None = None) -> Path:
    require_file(limine_bin, "limine binary")
    require_file(limine_conf, "limine.conf")
    bios_sys = require_file(binaries_dir / "limine-bios.sys", "limine-bios.sys")

    kbin = build_kernel(linker)
    build_user()
    staged_dir = stage_rootfs(pack_dir)

    img_path = Path(f"{image_name}.img")
    with open(img_path, "wb") as f:
        f.truncate(img_size_mib * 1024 * 1024)

    run([
        "sgdisk",
        "--clear",
        f"--new=1:{bios_part_start}:{bios_part_end}", "--typecode=1:EF02",
        f"--new=2:{boot_part_start}:{boot_part_end}", "--typecode=2:EF00",
        f"--new=3:{data_part_start}:{data_part_end}", "--typecode=3:8300",
        img_path,
    ])
    run([limine_bin, "bios-install", img_path])

    boot_img = f"{img_path}@@{boot_part_offset}"
    run(["mformat", "-i", boot_img, "-T", str(boot_part_sectors), "-h", str(img_heads), "-s", str(img_sectors_per_track), "-c", "1", "::"])
    run(["mmd", "-i", boot_img, "::/boot", "::/boot/limine"])
    run(["mcopy", "-i", boot_img, kbin, "::/boot"])
    run(["mcopy", "-i", boot_img, limine_conf, bios_sys, "::/boot/limine"])

    if data_part_blocks > 0:
        with tempfile.NamedTemporaryFile(delete=False, suffix=".ext2") as pf:
            part_img = Path(pf.name)
        try:
            pack_ext2_partition(part_img, staged_dir, label=label, blocks=data_part_blocks)
            inject_partition(img_path, part_img, data_part_offset)
        finally:
            part_img.unlink(missing_ok=True)

    return img_path


def disk_arg(flag_path: Path | None, default_path: Path, dev_name: str, dev_type: str, extra: str) -> list[str]:
    target = flag_path or default_path
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        with open(target, "wb") as f:
            f.truncate(16 * 1024 * 1024)
    return ["-drive", f"id={dev_name},file={target},if=none,format=raw", "-device", f"{dev_type},drive={dev_name},{extra}"]


def net_arg(net_mode: str, netdev_spec: str | None) -> list[str]:
    if net_mode == "none":
        return []
    if netdev_spec:
        return ["-netdev", netdev_spec, "-device", "e1000e,netdev=net0"]
    if net_mode == "tap":
        return ["-netdev", "tap,id=net0,script=no,downscript=no", "-device", "e1000e,netdev=net0"]
    return list(qemu_net_default)


def clean(dist: bool = False):
    for p in (
        obj_dir,
        kernel_bin.parent,
        user_obj_dir,
        user_bin_dir,
        system_obj_dir,
        system_bin_dir,
        programs_obj_dir,
        programs_bin_dir,
        library_obj_dir,
        rootfs_stage_dir,
        Path(f"{image_name}.img"),
        nvme_img_default,
        usb_img_default,
    ):
        if p.is_dir():
            shutil.rmtree(p, ignore_errors=True)
        else:
            p.unlink(missing_ok=True)
    if dist:
        shutil.rmtree(out_dir, ignore_errors=True)


def run_check(checks: str | None) -> int:
    tidy = shutil.which("clang-tidy") or shutil.which("clang-tidy-20") or shutil.which("clang-tidy-19")
    if not tidy:
        sys.exit("error: clang-tidy not found")
    files = collect_files(kernel_dir, (".c",)) + collect_files(library_dir, (".c",)) + collect_files(programs_dir, (".c",)) + collect_files(user_dir, (".c",))
    skip = {"-O0", "-O1", "-O2", "-O3", "-Os", "-Oz", "-Ofast", "-g", "-pipe"}
    cmd = [tidy, "--quiet", "--fix"]
    if checks:
        cmd.append(f"--checks={checks}")
    rc = 0
    for src in files:
        base_flags = cflags if kernel_dir in src.parents or src.parent == kernel_dir else user_cflags
        filtered = [x for x in base_flags if x not in skip]
        res = subprocess.run([tidy, *cmd[1:], str(src), "--", *filtered], check=False)
        if res.returncode != 0:
            rc = res.returncode
    return rc


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("target", nargs="?", default="img", choices=["img", "kernel", "user", "run", "run-uefi", "clean", "distclean", "check"])
    parser.add_argument("--checks", default=None)
    parser.add_argument("--linker", default=None)
    parser.add_argument("--label", default="WINDOGE")
    parser.add_argument("--pack", type=Path, default=None)
    parser.add_argument("--nvme", action="store_true")
    parser.add_argument("--nvme-disk", type=Path, default=None)
    parser.add_argument("--usb", action="store_true")
    parser.add_argument("--usb-disk", type=Path, default=None)
    parser.add_argument("--net", choices=["user", "tap", "none"], default="user")
    parser.add_argument("--netdev", default=None, help="Custom -netdev spec using id=net0, e.g. 'user,id=net0,hostfwd=tcp::2222-:22'")
    args = parser.parse_args()

    img_path = Path(f"{image_name}.img")
    extra_drives = []
    if args.nvme:
        extra_drives.extend(disk_arg(args.nvme_disk, nvme_img_default, "nvme0", "nvme", "serial=deadbeef"))
    if args.usb:
        extra_drives.extend(disk_arg(args.usb_disk, usb_img_default, "usb0", "usb-storage", ""))

    if args.target == "kernel":
        build_kernel(resolve_linker(args.linker))
    elif args.target == "user":
        build_user()
    elif args.target == "img":
        build_img(resolve_linker(args.linker), label=args.label, pack_dir=args.pack)
    elif args.target in ("run", "run-uefi"):
        require_file(img_path, "disk image")
        cmd = [
            "qemu-system-x86_64",
            "-drive", f"id=disk,file={img_path},if=none,format=raw",
            "-device", "ide-hd,drive=disk,bus=ide.0",
            *qemu_flags,
            *net_arg(args.net, args.netdev),
            *extra_drives,
        ]
        if args.target == "run-uefi":
            require_file(ovmf_fd, "OVMF firmware")
            cmd.extend(qemu_uefi_fw)
        run(cmd)
    elif args.target == "clean":
        clean(dist=False)
    elif args.target == "distclean":
        clean(dist=True)
    elif args.target == "check":
        sys.exit(run_check(args.checks))


if __name__ == "__main__":
    main()
