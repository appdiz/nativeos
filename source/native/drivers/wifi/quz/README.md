# Intel QuZ/JF1 on NativeOS

Use the standard Live/Install ISO. Selection is by PCI function and radio, independent of PC brand. Native binds the first successfully probed adapter in PCI inventory order. It runs one station at a time. Intel 8265 keeps its API 36 driver. QuZ requires Intel 8086:a0f0 revision 20, subsystem 8086:42a4, CSR revision 0x351 and RF 0x108110. Other A0F0 variants are not interchangeable. Refuse unverified MMIO mappings, an already active bus master or active DMA translation.

## Firmware and build

Provide your own `iwlwifi-QuZ-a0-jf-b0-77.ucode` from linux-firmware. This driver checks the exact API 77 revision, 1,322,980 bytes, SHA-256 `9bcef13f878c4d3310281fb155c409a8c0ae236a689fa7c7810bce225c88650d`. A different file with the same name is rejected. No firmware is bundled in the repository.

From the repository root, build a Live ISO with the firmware on its EFI partition.

```sh
NATIVE_QUZ_FIRMWARE=/path/to/iwlwifi-QuZ-a0-jf-b0-77.ucode bash source/native/build.sh
```

Without this option the ISO contains the driver only. For installed systems place the file in `/workspace/firmware/` or in `/EFI/NativeOS/` on the installed EFI partition. The EFI file takes priority. The installer does not copy optional firmware from the ISO. Reboot after changing the EFI file.

The C driver owns PCI, DMA, task scheduling and the station. Only the portable build compiles the QuZ command transport with G++ (C++17, freestanding, no exceptions or RTTI). Set `NATIVE_QUZ=0` to build without it. No paired loader, Windows client or saved profile is required.

## Connect and verify

In Settings → Wi-Fi, choose Scan or press R. Select a WPA2 Personal network with the mouse or arrows and Enter. Type the password (8–63 printable ASCII characters) and press Enter. Esc cancels entry. Stop disconnects or cancels a scan. Re-enter the password after reboot. Open networks, WPA3-only access points and persistent credentials are outside this flow.

Check for a DHCP address, then verify ARP and ping from a peer on the same network. Repeat after disconnect, lease expiry and reboot with Ethernet both up and down. Test the 8265 separately. Wireless SSH/SFTP is outside this change.

## Scheduling and shutdown

The transport has no validated MSI route. Its register waits yield through Native's radio task and engine deadlines (10 or 100 microseconds for polling, 6 milliseconds for reset). A 45-second deadline bounds startup in addition to command-specific limits. Connected RX uses a 20 ms fallback. The 8265 retains its IRQ path. Both drivers use Native's WPA2 primitives, station lease handling, ARP and ICMP. At expiry the station reacquires DHCP over the associated link, with five attempts per phase. The wired lease remains independent.

Power transitions fence new requests and drain the task. A stop asks the controller to halt and disables bus mastering before freeing DMA. An unconfirmed stop retains the allocation until reboot.
