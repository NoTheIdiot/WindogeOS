## WindogeOS
Not unix. Also lightweight and tiny. Still CLI idk.

## Minimum requirements
 - Practically all 64 bit x86_64 can work
 - Needs 3MB of RAM.
 - Needs 6MB of SSD.
 

That's pretty much it, want to know features?
I... don't know try out the OS first.

## Updates
To see updates, read release descriptions or read the code (which is a terrible idea)
No need for reading the commits because they suck asssss.

## How to compile and run?
### Compiling
If you are on Windows, install WSL with `wsl --install Ubuntu`.

Install the following (debian/ubuntu/mint):
```
sudo apt update
sudo apt install -y sgdisk nasm exfat-fuse mtools qemu-system clang llvm lld exfatprogs
```

Arch systems:
```
sudo pacman -Syu sgdisk exfat-fuse nasm qemu-system mtools clang llvm lld exfatprogs
```

Clone the github repo via `git clone https://github.com/NoTheIdiot/WindogeOS`, should take a while or a few seconds depending if you have potato internet or nasa internet, then get into project directory. (`cd WindogeOS`)

Compile and build the operating system: `python compile.py`
Then use `python compile.py run` to boot the disk image in a virtual machine.


### Booting on real hardware (very wow)
__*Note*__: It's probably not a good idea to flash WindogeOS to your main machine. A test machine or an older spare machine is a better idea. If you want to use this on your main machine, maybe wait till it's actually usable? (same time as 2.3 gd release lol)

WindogeOS can now support SATA and NVME. No USB MSC yet, so just flash it into a hard drive: `sudo dd if=/path/to/WindogeOS/windoge_os.img of=your_drive bs=4M status=progress conv=fsync`

## Contributing
Thanks for contributing :)

You can do anything but remind me if there are alot of or major 
changes in your fork, thanks :D

Thanks for contributing!
Do anything as long it actually boots and does the thing changed well.
Don't change anything too major unless it really needs to.