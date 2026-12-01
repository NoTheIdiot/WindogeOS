## About WindogeOS
not unix

* Doge filled OS that fits in just 4 floppies
* Free and lightweight operating system
* Easy to use on the command line
* Doesn't make your RAM want to commit sudoku

## Minimum requirements
Most x86_64 CPUs will work. Intel Atoms, early Pentiums (2000-2010), and Core 2 Duos are well tested
and very compatible.

Literally just 6MB of SSD and 4-5MB of RAM (i forgot to change readme lol)

## Updates
To see updates, read commits and release descriptions.

## How to compile and run?
__*Note*__: these instructions are meant for Debian / Ubuntu.
Building on Arch Linux and other distros is possible by changing a few packages/package names.

### Compiling
If you are on Windows, install WSL with `wsl --install Ubuntu`.

- install `git`, `python`, `clang`, `lld`, `llvm`, `mtools`, `exfatprogs`,
  and `exfat-fuse`. Install `ovmf` to run a UEFI image in QEMU.

- clone the github repo via `git clone https://github.com/NoTheIdiot/WindogeOS`

- cd into project directory (`cd WindogeOS`)

- compile source code: `python3 compile.py build`
  This does not require `sudo`.

  Run `python3 compile.py run` to rebuild and boot the disk image in QEMU.
  Run `python3 compile.py test-net` to build and boot QEMU, then check ICMP
  ping and a TCP connection to `1.1.1.1:443`. This TCP transport is a base
  for HTTPS; TLS is not implemented yet.
  From the shell, run `/programs/ping <IPv4 address> [count]`. The libc
  wrappers in `dogec/dogeio.h` expose `net_ping_ipv4` and the TCP
  `tcp_connect`/`tcp_send`/`tcp_recv`/`tcp_close` calls.
  Run `/system/settings` to choose the default shell, one of the bundled
  terminal fonts, or a terminal text color. Changes are saved in `.windoge`
  and take effect after reboot.

### Booting on real hardware (very wow)
__*Note*__: It's probably not a good idea to flash WindogeOS to your main machine. A test 
machine or an older spare machine is a better idea.

WindogeOS can now support SATA, but not USB, even just a USB keyboard 
driver. Nothing special, do the same flashing.

To flash to a hard drive:
`sudo dd if=/path/to/WindogeOS/windoge_os.img of=your_drive bs=4M status=progress conv=fsync`


## Contributing
Thanks for contributing :) Every PR helps end the RAM crisis :D

You can do anything but remind me if there are alot of or major 
changes in your fork, thanks :D
