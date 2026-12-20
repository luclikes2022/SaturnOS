CC = gcc
AS = as
LD = ld

CFLAGS = -m32 -ffreestanding -O2 -Wall -Wextra -fno-exceptions -fno-stack-protector
ASFLAGS = --32
LDFLAGS = -m elf_i386 -T linker.ld

BUILD_DIR = build
ISO_STAGE = $(BUILD_DIR)/iso
ISO_FILE = $(BUILD_DIR)/saturnos.iso
DISK_IMG = $(BUILD_DIR)/disk.img
SSD_IMG = $(BUILD_DIR)/ssd.img

# Main OS objects
OBJS = $(BUILD_DIR)/boot.o $(BUILD_DIR)/kernel.o $(BUILD_DIR)/pci.o $(BUILD_DIR)/rtl8139.o $(BUILD_DIR)/net.o $(BUILD_DIR)/ahci.o $(BUILD_DIR)/disk.o $(BUILD_DIR)/xhci.o $(BUILD_DIR)/usb_hid.o

# SaturnInstall standalone installer objects (with PCI + xHCI + USB HID keyboard support)
INSTALLER_OBJS = $(BUILD_DIR)/saturnboot.o $(BUILD_DIR)/saturninstall.o $(BUILD_DIR)/pci.o $(BUILD_DIR)/ahci.o $(BUILD_DIR)/disk.o $(BUILD_DIR)/xhci.o $(BUILD_DIR)/usb_hid.o

QEMU = qemu-system-x86_64 -enable-kvm
OVMF_BIOS = -bios /usr/share/ovmf/OVMF.fd
QEMU_NET = -netdev user,id=net0 -device rtl8139,netdev=net0
QEMU_AHCI = -device ich9-ahci,id=ahci -drive id=disk,file=$(SSD_IMG),if=none,format=raw -device ide-hd,drive=disk,bus=ahci.0
QEMU_USB = -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0

.PHONY: all run run-only run-ssd clean

all: $(ISO_FILE)

$(BUILD_DIR)/%.o: %.s
	mkdir -p $(BUILD_DIR)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD_DIR)/%.o: %.c
	mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# 1. Build Main OS kernel
$(BUILD_DIR)/saturnos.bin: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $(BUILD_DIR)/saturnos.bin

# 2. Build SaturnInstall kernel
$(BUILD_DIR)/saturninstall.bin: $(INSTALLER_OBJS) linker.ld
	$(LD) $(LDFLAGS) $(INSTALLER_OBJS) -o $(BUILD_DIR)/saturninstall.bin

# 3. Build bootable UEFI SSD payload image (64M GPT FAT32 ESP)
$(DISK_IMG): $(BUILD_DIR)/saturnos.bin iso/boot/grub/grub-ssd.cfg
	mkdir -p $(BUILD_DIR)
	dd if=/dev/zero of=$(DISK_IMG) bs=1M count=64
	parted -s $(DISK_IMG) mklabel gpt
	parted -s $(DISK_IMG) mkpart primary fat32 1MiB 100%
	parted -s $(DISK_IMG) set 1 esp on
	mformat -i $(DISK_IMG)@@1M -F ::
	mmd -i $(DISK_IMG)@@1M ::/boot
	mmd -i $(DISK_IMG)@@1M ::/boot/grub
	mmd -i $(DISK_IMG)@@1M ::/EFI
	mmd -i $(DISK_IMG)@@1M ::/EFI/BOOT
	mcopy -i $(DISK_IMG)@@1M $(BUILD_DIR)/saturnos.bin ::/boot/saturnos.bin
	mcopy -i $(DISK_IMG)@@1M iso/boot/grub/grub-ssd.cfg ::/boot/grub/grub.cfg
	printf 'search --no-floppy --file --set=root /boot/grub/grub.cfg\nset prefix=($$root)/boot/grub\n' > $(BUILD_DIR)/grub-early.cfg
	grub-mkimage -O x86_64-efi -o $(BUILD_DIR)/BOOTX64.EFI -c $(BUILD_DIR)/grub-early.cfg -p "/boot/grub" part_gpt part_msdos fat search search_fs_file multiboot2 normal gfxterm all_video efi_gop
	mcopy -i $(DISK_IMG)@@1M $(BUILD_DIR)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI

# 4. Package Live ISO with both kernels + disk.img payload
$(ISO_FILE): $(BUILD_DIR)/saturnos.bin $(BUILD_DIR)/saturninstall.bin $(DISK_IMG) iso/boot/grub/grub.cfg
	mkdir -p $(ISO_STAGE)/boot/grub
	cp $(BUILD_DIR)/saturnos.bin $(ISO_STAGE)/boot/saturnos.bin
	cp $(BUILD_DIR)/saturninstall.bin $(ISO_STAGE)/boot/saturninstall.bin
	cp $(DISK_IMG) $(ISO_STAGE)/boot/disk.img
	cp iso/boot/grub/grub.cfg $(ISO_STAGE)/boot/grub/grub.cfg
	grub-mkrescue -o $(ISO_FILE) $(ISO_STAGE)
	rm -rf $(ISO_STAGE)

# 5. Create blank virtual SSD if missing (128M so CFG_LBA sits safely past 64M)
$(SSD_IMG):
	mkdir -p $(BUILD_DIR)
	qemu-img create -f raw $(SSD_IMG) 128M

# Boot Live ISO with UEFI + AHCI virtual SSD attached
run: $(ISO_FILE) $(SSD_IMG)
	$(QEMU) $(OVMF_BIOS) -boot d -cdrom $(ISO_FILE) $(QEMU_AHCI) $(QEMU_NET) $(QEMU_USB) -m 512M

run-only: $(ISO_FILE) $(SSD_IMG)
	$(QEMU) $(OVMF_BIOS) -boot d -cdrom $(ISO_FILE) $(QEMU_AHCI) $(QEMU_NET) $(QEMU_USB) -m 512M

# Boot directly from installed UEFI + AHCI SSD
run-ssd: $(SSD_IMG)
	$(QEMU) $(OVMF_BIOS) $(QEMU_AHCI) $(QEMU_NET) $(QEMU_USB) -m 512M

clean:
	rm -rf $(BUILD_DIR)
