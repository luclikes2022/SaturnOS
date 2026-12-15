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

# Main OS objects (added ata.o so kernel.c can read LBA 39999)
OBJS = $(BUILD_DIR)/boot.o $(BUILD_DIR)/kernel.o $(BUILD_DIR)/pci.o $(BUILD_DIR)/rtl8139.o $(BUILD_DIR)/net.o $(BUILD_DIR)/ata.o

# SaturnInstall standalone installer objects
INSTALLER_OBJS = $(BUILD_DIR)/saturnboot.o $(BUILD_DIR)/saturninstall.o $(BUILD_DIR)/ata.o

QEMU_NET = -netdev user,id=net0 -device rtl8139,netdev=net0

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

# 3. Build bootable hybrid (BIOS + UEFI) SSD payload image
$(DISK_IMG): $(BUILD_DIR)/saturnos.bin iso/boot/grub/grub-ssd.cfg
	mkdir -p $(BUILD_DIR)
	dd if=/dev/zero of=$(DISK_IMG) bs=1M count=16
	parted -s $(DISK_IMG) mklabel msdos
	parted -s $(DISK_IMG) mkpart primary fat32 1MiB 100%
	parted -s $(DISK_IMG) set 1 boot on
	mformat -i $(DISK_IMG)@@1M -F ::
	mmd -i $(DISK_IMG)@@1M ::/boot
	mmd -i $(DISK_IMG)@@1M ::/boot/grub
	mmd -i $(DISK_IMG)@@1M ::/EFI
	mmd -i $(DISK_IMG)@@1M ::/EFI/BOOT
	mcopy -i $(DISK_IMG)@@1M $(BUILD_DIR)/saturnos.bin ::/boot/saturnos.bin
	mcopy -i $(DISK_IMG)@@1M iso/boot/grub/grub-ssd.cfg ::/boot/grub/grub.cfg
	grub-mkimage -O x86_64-efi -o $(BUILD_DIR)/BOOTX64.EFI -p "(hd0,msdos1)/boot/grub" part_msdos fat multiboot2 normal gfxterm all_video efi_gop
	mcopy -i $(DISK_IMG)@@1M $(BUILD_DIR)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	grub-mkimage -O i386-pc -o $(BUILD_DIR)/core.img -p "(hd0,msdos1)/boot/grub" biosdisk part_msdos fat multiboot2 normal gfxterm all_video
	dd if=/usr/lib/grub/i386-pc/boot.img of=$(DISK_IMG) bs=446 count=1 conv=notrunc
	dd if=$(BUILD_DIR)/core.img of=$(DISK_IMG) bs=512 seek=1 conv=notrunc

# 4. Package Live ISO with both kernels + disk.img payload
$(ISO_FILE): $(BUILD_DIR)/saturnos.bin $(BUILD_DIR)/saturninstall.bin $(DISK_IMG) iso/boot/grub/grub.cfg
	mkdir -p $(ISO_STAGE)/boot/grub
	cp $(BUILD_DIR)/saturnos.bin $(ISO_STAGE)/boot/saturnos.bin
	cp $(BUILD_DIR)/saturninstall.bin $(ISO_STAGE)/boot/saturninstall.bin
	cp $(DISK_IMG) $(ISO_STAGE)/boot/disk.img
	cp iso/boot/grub/grub.cfg $(ISO_STAGE)/boot/grub/grub.cfg
	grub-mkrescue -o $(ISO_FILE) $(ISO_STAGE)
	rm -rf $(ISO_STAGE)

# 5. Create blank virtual SSD if missing
$(SSD_IMG):
	mkdir -p $(BUILD_DIR)
	qemu-img create -f raw $(SSD_IMG) 64M

# Boot Live ISO with virtual SSD attached (-boot d forces CD-ROM first)
run: $(ISO_FILE) $(SSD_IMG)
	qemu-system-i386 -boot d -cdrom $(ISO_FILE) -hda $(SSD_IMG) $(QEMU_NET)

run-only: $(SSD_IMG)
	qemu-system-i386 -boot d -cdrom $(ISO_FILE) -hda $(SSD_IMG) $(QEMU_NET)

# Boot directly from installed SSD
run-ssd: $(SSD_IMG)
	qemu-system-i386 -hda $(SSD_IMG) $(QEMU_NET)

clean:
	rm -rf $(BUILD_DIR)
