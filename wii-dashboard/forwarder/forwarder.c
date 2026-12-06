/* Channel forwarder: loads apps/ha-dashboard/boot.dol from USB (or SD) and
 * starts it. Linked low like any app; the DOL is read into MEM2 and a small
 * position-independent stub at 0x80001800 copies it into place, since the
 * dashboard's own sections overwrite this program. */
#include <gccore.h>
#include <ogc/machine/processor.h>
#include <fat.h>
#include <sdcard/wiisd_io.h>
#include <ogc/usbstorage.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define APP_DIR "/apps/ha-dashboard"
#define STUB_ADDR 0x80001800

typedef struct {
	u32 text_off[7], data_off[11];
	u32 text_addr[7], data_addr[11];
	u32 text_size[7], data_size[11];
	u32 bss_addr, bss_size, entry;
} dol_header;

/* r3 = DOL in memory. Copies all 18 sections word by word, flushing each
 * word to RAM and out of the instruction cache, clears the BSS and jumps to
 * the entry point. Only relative branches and no stack, so it runs from
 * wherever it is copied to. */
extern const u8 stub_start[], stub_end[];
__asm__(
	"	.section .rodata\n"
	"	.balign 4\n"
	"	.globl stub_start\n"
	"stub_start:\n"
	"	li 4, 0\n"
	"1:	cmpwi 4, 18\n"
	"	bge 4f\n"
	"	slwi 5, 4, 2\n"
	"	addi 6, 5, 0x90\n"
	"	lwzx 7, 3, 6\n"		/* size */
	"	cmpwi 7, 0\n"
	"	beq 3f\n"
	"	lwzx 8, 3, 5\n"		/* file offset */
	"	add 8, 8, 3\n"
	"	addi 6, 5, 0x48\n"
	"	lwzx 9, 3, 6\n"		/* load address */
	"2:	lwz 10, 0(8)\n"
	"	stw 10, 0(9)\n"
	"	dcbst 0, 9\n"
	"	sync\n"
	"	icbi 0, 9\n"
	"	addi 8, 8, 4\n"
	"	addi 9, 9, 4\n"
	"	addic. 7, 7, -4\n"
	"	bgt 2b\n"
	"3:	addi 4, 4, 1\n"
	"	b 1b\n"
	"4:	lwz 9, 0xd8(3)\n"		/* bss */
	"	lwz 7, 0xdc(3)\n"
	"	li 10, 0\n"
	"	cmpwi 7, 0\n"
	"	ble 6f\n"
	"5:	stw 10, 0(9)\n"
	"	dcbst 0, 9\n"
	"	addi 9, 9, 4\n"
	"	addic. 7, 7, -4\n"
	"	bgt 5b\n"
	"6:	sync\n"
	"	isync\n"
	"	lwz 9, 0xe0(3)\n"		/* entry */
	"	mtctr 9\n"
	"	bctr\n"
	"	.globl stub_end\n"
	"stub_end:\n"
	"	.previous\n");

static void fail(const char *msg)
{
	printf("\n  %s\n\n  Returning to the Wii menu...\n", msg);
	sleep(8);
	SYS_ResetSystem(SYS_RETURNTOMENU, 0, 0);
}

static FILE *open_app(char *dev)
{
	const DISC_INTERFACE *ifs[] = { &__io_usbstorage, &__io_wiisd };
	const char *names[] = { "usb", "sd" };
	for (int i = 0; i < 2; i++) {
		printf("  Looking on %s...\n", names[i]);
		/* USB drives can take a few seconds to spin up. */
		for (int t = 0; t < (i == 0 ? 20 : 1); t++) {
			if (ifs[i]->startup() && ifs[i]->isInserted())
				break;
			usleep(250000);
		}
		if (!fatMountSimple(names[i], ifs[i]))
			continue;
		char path[64];
		snprintf(path, sizeof(path), "%s:" APP_DIR "/boot.dol", names[i]);
		FILE *f = fopen(path, "rb");
		if (f) {
			strcpy(dev, names[i]);
			return f;
		}
		fatUnmount(names[i]);
	}
	return NULL;
}

int main(void)
{
	VIDEO_Init();
	GXRModeObj *rmode = VIDEO_GetPreferredMode(NULL);
	void *xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	console_init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();

	printf("\n\n\n  Home Assistant\n\n");

	char dev[8];
	FILE *f = open_app(dev);
	if (!f) {
		fail(APP_DIR "/boot.dol not found on USB or SD.");
		return 0;
	}

	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	printf("  Loading %s:" APP_DIR "/boot.dol (%ld KB)...\n", dev, size / 1024);

	/* MEM2 above everything libogc has handed out, so neither the USB
	 * driver's buffers nor the dashboard's MEM1 sections overlap it. */
	u8 *buf = (u8 *)(((u32)SYS_GetArena2Lo() + 0xFFFF) & ~0xFFFF);
	if (size < (long)sizeof(dol_header) || size > 0x1000000 ||
	    (u32)buf + size > (u32)SYS_GetArena2Hi()) {
		fclose(f);
		fail("boot.dol has an unexpected size.");
		return 0;
	}
	SYS_SetArena2Lo(buf + size);
	if (fread(buf, 1, size, f) != (size_t)size) {
		fclose(f);
		fail("Could not read boot.dol.");
		return 0;
	}
	fclose(f);
	fatUnmount(dev);

	/* 18 sections: offsets, then load addresses, then sizes. */
	const u32 *w = (const u32 *)buf;
	for (int i = 0; i < 18; i++) {
		u32 off = w[i], addr = w[18 + i], sz = w[36 + i];
		if (sz && (off + sz > (u32)size || addr < 0x80003000 || addr + sz > 0x81700000)) {
			fail("boot.dol is damaged.");
			return 0;
		}
	}
	printf("  Starting...\n");
	DCFlushRange(buf, size);

	u32 stub_len = stub_end - stub_start;
	SYS_ResetSystem(SYS_SHUTDOWN, 0, 0);
	u32 level;
	_CPU_ISR_Disable(level);
	(void)level;

	memcpy((void *)STUB_ADDR, stub_start, stub_len);
	DCFlushRange((void *)STUB_ADDR, stub_len);
	ICInvalidateRange((void *)STUB_ADDR, stub_len);
	((void (*)(void *))STUB_ADDR)(buf);
	return 0;
}
