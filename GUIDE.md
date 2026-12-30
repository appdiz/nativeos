# NativeOS setup guide

[Overview](README.md) · [Source map](source/native/README.md) · [Event engine](source/native/core/ENGINE.md)

## Build and test

Run the [desktop build](README.md#build-and-test) first. Use x86-64 Linux or WSL with GNU-EFI, GCC, make, binutils, file, Rust, Cargo, Python 3.10+, cryptography and ca-certificates. The default TinyCC guest build also needs Clang with a RISC-V target, LLD and llvm-objcopy. The host tests use AddressSanitizer and UBSan. The first build downloads locked Rust dependencies. Set `EFI_PREFIX` if GNU-EFI is installed outside `/usr`.

### Build the portable ISO

Use x86-64 Linux or WSL with Python 3.10 or later, Python cryptography, xorriso, dosfstools, mtools, gdisk, GNU-EFI, GCC, binutils, file, Rust and Cargo. The automated boot test also uses QEMU and OVMF. Under Ubuntu the extra packages include `clang lld llvm make ca-certificates python3-cryptography xorriso dosfstools mtools gdisk qemu-system-x86 ovmf`.

```sh
cd source/native
bash build.sh
bash packages/check.sh
python3 media/check.py build/portable/NativeOS.iso --screens build/proof
python3 media/check-install.py build/portable/NativeOS.iso --screens build/installer
```

The [portable guide](source/native/media/README.md) covers Live, install requirements and recovery. The ISO uses a shared FAT boot partition for optical and USB boot. The readme sits in the optical filesystem. Use a UEFI VM with [Secure Boot off](#secure-boot), 512 MiB or more and an xHCI keyboard. Compare the ISO with the SHA-256 checksum supplied with that build. Local builds write `SHA256SUMS` beside the ISO. The [archived Dell 20.12 list](releases/20.12/SHA256SUMS) covers only that older EFI package. The optional 1920 × 1080 wallpaper is loaded from `build/Alpine.bgrx` or the file named by `NATIVE_WALLPAPER`. A clean source checkout uses a solid background if the asset is absent.

The production test creates its own files in a temporary directory. It runs a Live session, cancels an installation, verifies the original disk hash, installs to an empty partition, checks for rejected repeat installs, installs both apps, the audio profile and the HDA filter, exercises TinyCC and a local C window, verifies offline compiler removal and reinstall across cold boots without the ISO and checks adjacent bytes and the FAT filesystem. It does not mount a host drive or use the network.

Push the tested `main` commit to both [terrafirma2021/nativeos](https://github.com/terrafirma2021/nativeos) and [terrafirma2026/nativeos](https://github.com/terrafirma2026/nativeos). Verify that both remote branch IDs match `git rev-parse main`. GitHub Pages publishes `docs/` from the 2026 repository.

See [Store signing](source/native/packages/README.md) before making a release. Version 21.1 pins the owner’s public key. Keep the signing file outside the repository and retain a protected backup of the signing account. Verify live downloads with the optional [network test](source/native/network/https/README.md). The manual [release workflow](.github/workflows/native-preview.yml) on the 2026 repository builds and tests `main`. It stages an ISO, catalogue and checksums for review in a draft release.

### Install to a drive

Press **D** on the ISO. Check the drive model, serial when available, capacity and partition map. **R** refreshes the list. Select an unallocated gap, a blank drive or an eligible FAT32 partition with unused space at the end. The confirmation screen shows the exact sectors. Read the [installation guide](source/native/media/README.md) before saving. NativeOS uses a separate EFI partition and can coexist with NTFS and Linux partitions on the same physical disk. The existing firmware order is preserved when you opt to append the NativeOS entry.

For plain NTFS or ext4, the [Ubuntu Live helper](source/native/media/partition/README.md) on the ISO can create a gap offline. Back up important files and keep recovery keys available. For encrypted disks, use the owning operating system's disk tools. The installer supports standard 128-entry GPT and 512-byte logical sectors on NVMe or direct SATA AHCI. RAID, VMD and 4Kn are outside this preview.

### Secure Boot

**The preview ISO is unsigned. It needs Secure Boot off for both the live session and the installed desktop.** NativeOS boots directly through UEFI. The installer leaves firmware security settings and keys alone.

To keep Secure Boot enabled on your PC, [try the preview in a virtual machine](#try-the-desktop-in-qemu) with Secure Boot off. If the firmware rejects the boot application, the NativeOS menu cannot appear.

The Store still verifies its catalogue. **Update NativeOS** needs a [release signed by the NativeOS maintainer](source/native/media/updates.md). The preview ISO can run live and install a fresh system. It cannot supply an update.

### Try the desktop in QEMU

After building the ISO, run this from the repository root on Linux with QEMU and OVMF. Set `iso` to the preview ISO you want to try. Adjust `ovmf` if your distribution uses another firmware directory.

```sh
iso=source/native/build/portable/NativeOS.iso
ovmf=/usr/share/OVMF
qemu-system-x86_64 -machine q35 -accel tcg -cpu max -smp 4 -m 512 -nic none \
  -drive if=pflash,format=raw,readonly=on,file="$ovmf/OVMF_CODE_4M.fd" \
  -drive if=pflash,format=raw,snapshot=on,file="$ovmf/OVMF_VARS_4M.fd" \
  -device qemu-xhci,id=x -device usb-kbd,bus=x.0 -device usb-mouse,bus=x.0 \
  -drive media=cdrom,format=raw,readonly=on,file="$iso"
```

Press Enter for **Try NativeOS**. The VM has a read-only CD and no writable drive. Its firmware settings are temporary. Choose **Start → Shut down** to exit. Changes to the live workspace disappear at shutdown.

### Automated VM tests

Install QEMU for x86-64, OVMF, Python 3, gdisk, mtools and dosfstools. From the repository root, run the production image with a temporary disk and emulated USB keyboard.

```sh
cd source/native
python3 media/check.py build/portable/NativeOS.iso --power-only
```

This uses the same Live ISO test as the full suite. It opens Start, cancels one power request and confirms shutdown with the other Windows key.

## Wireless adapters

The standard Live/Install build supports the Intel 8265 path and a [QuZ/JF1 transport](source/native/drivers/wifi/quz/README.md). The QuZ transport needs a C++17 compiler and matching firmware. Use `NATIVE_QUZ=0` for a build without that transport. Open Settings → Wi-Fi to scan, select a WPA2 Personal network and enter its password for this session.

## Dell debug profile

The original Dell installation is a separate hardware test target. From the repository root, `bash source/native/build.sh --dell-debug` writes `source/native/build/dell-debug/native.efi`. The ISO never needs this file. The older instrumented VM uses a synthetic Dell layout and builds its own copy in a temporary directory. To run it, add G++, exfatprogs and ntfs-3g.

```sh
bash source/menu/make.sh
bash source/menu/build.sh
NATIVE_VM_CPU=max bash source/native/check-storage.sh
```

The [VM harness](source/native/check-storage.sh) uses disposable disks and an instrumented copy of NativeOS. Set `OVMF_CODE`, `OVMF_VARS` and `QEMU_DATA` if your distribution stores these files outside the default paths.

The [SSH](source/native/services/console/check.sh) and [SFTP](source/native/services/console/check-dual.sh) tests use temporary keys in an isolated network namespace. They require TUN, iproute2, OpenSSH and Python 3.

### Reference machine

The following details describe the existing OptiPlex setup. The [NVMe profile](source/native/platform/optiplex.h) and [partition checks](source/native/filesystem/labdisk.h) bind disk access to that layout. The Windows launchers in [client](client) assume the original network address and key paths.

### Boot and recovery

The [boot menu](source/menu) loads `Motion.bin` and `Native.efi` from `\EFI\OptiPlexLab`. Space pauses the countdown. Use the arrow keys and Enter to select **Bare Metal** or **Windows**, or Esc to return to firmware.

On the reference PC, F12 lets you select the Windows drive directly. The [recovery application](source/recovery) can start Windows from removable media. Build it with `bash source/recovery/build.sh`. The [Windows-first script](recovery/Windows-First.cmd) changes the original machine’s boot order and is specific to that setup.

### SSH and SFTP

The [console](source/native/services/console) uses the account `lab` on TCP port `2222`. Each machine needs a private `\EFI\OptiPlexLab\Console.key` file containing the 32-byte Ed25519 host seed followed by the workstation’s 32-byte public key. Keep this file private and out of source control. SSH stays off without provisioning.

On the reference workstation, the launchers use `lab_ed25519` and `known_hosts` under `%LOCALAPPDATA%\OptiPlexLab`. Verify the displayed IP address and pinned host key before connecting. Keep the service on a trusted LAN.

Use `help` to see available commands. Try `status`, `board`, `net` and `irq` to inspect the running machine. The `boot verify` command reads the current firmware boot entries.

SFTP exposes the workspace at `/workspace`, the EFI system partition at `/efi` and supported removable volumes at `/usb`, `/usb2` and so on. **Writes under `/efi` can affect Windows, NativeOS and the private host key.** Keep a recovery copy and verify any replacement before restarting. An interrupted overwrite can leave the machine unbootable. There is no automatic rollback.
