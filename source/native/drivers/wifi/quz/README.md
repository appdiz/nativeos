# Intel QuZ/JF1 on NativeOS

Use the standard Live/Install ISO. Selection is by PCI function and radio, independent of PC brand. Native binds the first successfully probed adapter in PCI inventory order. It runs one station at a time. Intel 8265 keeps its API 36 driver. QuZ requires Intel 8086:a0f0 revision 20, subsystem 8086:42a4, CSR revision 0x351 and RF 0x108110. Other A0F0 variants are not interchangeable. Refuse unverified MMIO mappings, an already active bus master or active DMA translation.

## Firmware and build

Provide your own `iwlwifi-QuZ-a0-jf-b0-77.ucode` from linux-firmware. This driver checks the exact API 77 revision, 1,322,980 bytes, SHA-256 `9bcef13f878c4d3310281fb155c409a8c0ae236a689fa7c7810bce225c88650d`. A different file with the same name is rejected. No firmware is bundled in the repository.

From the repository root, build a Live ISO with the firmware on its EFI partition.

```sh
NATIVE_QUZ_FIRMWARE=/path/to/iwlwifi-QuZ-a0-jf-b0-77.ucode bash source/native/build.sh
```

Without this option the ISO contains the driver only. For installed systems place the file in `/workspace/firmware/` or in `/EFI/NativeOS/` on the installed EFI partition. The EFI file takes priority. The installer verifies and copies optional firmware to the target EFI volume before publishing the boot file. Reboot after changing the EFI file.

The C driver owns PCI, DMA, task scheduling and the station. The standard GCC build includes the freestanding C transport. No paired loader, Windows client or saved profile is required.

## Connect and verify

In Settings → Wi-Fi, choose Scan or press R. Select a WPA2 Personal network with the mouse or arrows and Enter. Type the password (8–63 printable ASCII characters) and press Enter. Esc cancels entry. Stop disconnects or cancels a scan. Re-enter the password after reboot. Open networks, WPA3-only access points and persistent credentials are outside this flow.

Check for a DHCP address, then verify ARP and ping from a peer on the same network. Repeat after disconnect, lease expiry and reboot with Ethernet both up and down. Test the 8265 separately. Wireless SSH/SFTP is outside this change.

## Scheduling and shutdown

The driver requires a conventional MSI vector with address and data readback. MSI-X-only routing is unsupported. The handler increments the Native Wi-Fi interrupt sequence. Foreground work checks the cause and handles up to eight RX descriptors per batch. QuZ uses no periodic receive timer. Startup has a 45 second cap and separate command and association deadlines. DHCP and lease expiry use the station deadlines.

The ownership latch, INIT_DONE and MAC access do not have a validated ready interrupt here. The driver checks each once and fails closed if the controller needs more time. The 6 ms reset settling interval follows the existing Intel driver. A successful route installation does not prove delivery on hardware.

The dma report selects the bound adapter. QuZ tracks firmware, command, RX stream and TX channels independently. A data submission has a 750 ms deadline. Expiry takes the link offline and cancels outstanding channels. Only a verified controller halt, bus-master disable and reset permit DMA reuse. An unconfirmed stop quarantines pages until reboot. The shared DMA32 allocator checks the active cache policy. The additional inherited mapping check is required even when Native has no private page tables.
