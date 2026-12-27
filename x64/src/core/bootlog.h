#ifndef BOOTLOG_H
#define BOOTLOG_H

/* Boot-time diagnostics for bring-up on real hardware.
 *
 * boot_stage() prints a numbered line BEFORE each init step, so when the
 * machine hangs the last line on screen (and on serial) names the culprit.
 * With "debug" on the GRUB command line it also pauses ~1.2 s per stage so
 * the line can be read or photographed. */
void boot_stage(const char *name);
void boot_report(void);          /* firmware, boot loader, framebuffer, memory summary */
void boot_dmesg(void);           /* replay everything the console has printed */
void boot_delay_ms(unsigned ms); /* busy-wait on PIT channel 2 (works with interrupts off) */

#endif
