#include "vga.h"
#include "keyboard.h"
#include "io.h"
#include "idt.h"
#include "fb.h"
#include "font.h"
#include "window.h"
#include "mouse.h"
#include "cursor.h"
#include "recovery.h"
#include "fat32.h"
#include "fs_shell.h"
#include "paper.h"
#include "rtc.h"
#include "timer.h"
#include "cpu.h"
#include "meminfo.h"
#include "bootlog.h"
#include "heap.h"
#include "readline.h"
#include "multiboot.h"
#include "serial.h"
#include "gdt.h"
#include "input.h"
#include "vmm.h"
#include "fpu.h"
#include "sched.h"
#include "syscall.h"
#include "process.h"
#include "embedded.h"
#include "apic.h"
#include "blockdev.h"
#include "brkf_kernel.h"
#include "brkf_shell.h"
#include "paging.h"
#include "pmm.h"
#include "pci.h"
#include "version.h"
#include "desktop.h"
#include "settings.h"
#include "net.h"
#include "dhcp.h"
#include "dns.h"
#include "http.h"
#include "tls.h"
#include <stdint.h>

static void crash_test(const char *what);
static void cmd_run(const char *args);
static void cmd_http(const char *url);
#include "string.h"

/* Command buffer */
#define CMD_BUFFER_SIZE 256
char cmd_buffer[CMD_BUFFER_SIZE];
int cmd_pos = 0;

/* GUI mode flag */
int gui_mode = 0;

/* Format time with leading zeros */
void print_time_component(uint8_t val) {
    if (val < 10) vga_print("0");
    vga_print_int(val);
}

/* ---- "settings": look at and change the files under /Settings (see src/core/settings.h) ---- */

static void settings_print_item(const char *k, const char *v, void *ctx) {
    (void)ctx;
    vga_print("  "); vga_print(k); vga_print(" = "); vga_print(v); vga_print("\n");
}

static void settings_print_file(const char *file, void *ctx) {
    (void)ctx;
    vga_print("  "); vga_print(file); vga_print("\n");
}

static void settings_help(void) {
    vga_print("settings                       list the settings files\n");
    vga_print("settings <file>                show one file          e.g. settings OS/desktop\n");
    vga_print("settings <file> <name>         show one value\n");
    vga_print("settings <file> <name> <value> change a value (saved at once)\n");
    vga_print("Files live in /Settings on the BRKF disk as plain text: name=value, one per line.\n");
}

static void cmd_settings(const char *args) {
    while (*args == ' ') args++;
    if (!*args) {
        vga_print("Settings files (in /Settings):\n");
        int r = settings_list(settings_print_file, 0);
        if (r != 0) vga_print("  none found (no BRKF disk, or no /Settings folder yet)\n");
        vga_print("Try: settings OS/desktop      (settings help for more)\n");
        return;
    }
    if (strcmp(args, "help") == 0) { settings_help(); return; }

    /* split into file, name, value (the value is the rest of the line) */
    char file[64], key[48];
    const char *p = args;
    int n = 0;
    while (*p && *p != ' ' && n < (int)sizeof(file) - 1) file[n++] = *p++;
    file[n] = 0;
    while (*p == ' ') p++;
    n = 0;
    while (*p && *p != ' ' && n < (int)sizeof(key) - 1) key[n++] = *p++;
    key[n] = 0;
    while (*p == ' ') p++;
    const char *value = p;

    if (!key[0]) {                                                  /* show the whole file */
        settings_file_t f;
        if (settings_open(&f, file) != 0) { vga_print("settings: no such file: "); vga_print(file); vga_print("\n"); return; }
        vga_print(file); vga_print(":\n");
        if (settings_file_each(&f, settings_print_item, 0) == 0) vga_print("  (no settings in this file)\n");
        settings_close(&f);
        return;
    }
    if (!*value) {                                                  /* show one value */
        char v[128];
        if (settings_get(file, key, v, sizeof(v)) < 0) { vga_print(key); vga_print(" is not set in "); vga_print(file); vga_print("\n"); return; }
        vga_print(key); vga_print(" = "); vga_print(v); vga_print("\n");
        return;
    }
    int r = settings_set(file, key, value);                         /* change a value */
    if (r == 0) { vga_print("saved. The desktop reads its settings when it starts (gui).\n"); return; }
    vga_print("settings: could not save: ");
    vga_print(r == -22 ? "bad file name, setting name or value" : kbrkf_strerror(r));
    vga_print("\n");
}

void process_command(char *cmd) {
    if (strlen(cmd) == 0) return;
    if (blk_shell(cmd)) return;                  /* disks, blkread, blkwrite */
    
    if (strcmp(cmd, "help") == 0) {
        vga_print("BrackOS v" BRACKOS_VERSION " Commands:\n");
        vga_print("  help       - This message\n");
        vga_print("  echo STR   - Print text\n");
        vga_print("  clear      - Clear screen\n");
        vga_print("  info       - System info\n");
        vga_print("  mem        - Memory layout\n");
        vga_print("  cpu        - CPU info\n");
        vga_print("  time       - Current time (HH:MM:SS)\n");
        vga_print("  date       - Current date (YYYY-MM-DD)\n");
        vga_print("  ver        - Version\n");
        vga_print("  uptime     - System uptime\n");
        vga_print("  credits    - Project credits\n");
        vga_print("  mouse      - Mouse info\n");
        vga_print("  fs         - Filesystem info\n");
        vga_print("  gui        - Graphical desktop\n");
        vga_print("  settings   - View or change settings (settings help)\n");
        vga_print("  shutdown   - Halt\n");
        vga_print("  reboot     - Reboot\n");
        vga_print("  repeat N CMD - Run command N times\n");
        vga_print("  history    - Show recent commands (history clear)\n");
        vga_print("  bootinfo   - Firmware, display and memory as seen at boot\n");
        vga_print("  dmesg      - Everything the console printed since boot\n");
        vga_print("  disks      - List disks (IDE, NVMe, RAM)\n");
        vga_print("  blkread D L - Hex dump of sector L on disk D\n");
        vga_print("  mmio       - Device memory mappings (framebuffer, APIC, ...)\n");
        vga_print("  mmiotest   - Test mappings above 4 GB (needs RAM above 4 GB)\n");
        vga_print("  heap       - Kernel heap statistics\n");
        vga_print("  pmm        - Physical memory (page frame) statistics\n");
        vga_print("  brkf ...   - BRKF filesystem on the second disk (brkf help)\n");
        vga_print("  X args     - Run a program directly (Ctrl-C stops it)\n");
        vga_print("  run X args - Also run a program in user mode\n");
        vga_print("  progs      - List built-in programs (installed apps work too)\n");
        vga_print("  ps / kill  - List processes / kill a user process\n");
        vga_print("  apic       - Interrupt controller (APIC) information\n");
        vga_print("  lspci      - List PCI devices\n");
        vga_print("  ifconfig   - Network interface status\n");
        vga_print("  ping HOST  - Send ICMP echo requests (Ctrl-C stops)\n");
        vga_print("  dhcp       - Get an address from a DHCP server\n");
        vga_print("  nslookup H - Look up a host name\n");
        vga_print("  http URL   - Fetch an http:// or https:// URL and show it\n");
        vga_print("  cache      - Disk cache statistics (cache clear)\n");
        vga_print("  crashtest X - Deliberately crash: null, stack, write, exec\n");
        vga_print("\n");
        vga_print("Filesystem commands (A: drive):\n");
        vga_print("  ls [PATH]  - List directory\n");
        vga_print("  cd DIR     - Change directory\n");
        vga_print("  mkdir NAME - Create directory\n");
        vga_print("  nf NAME    - Create new file\n");
        vga_print("  paper FILE - Edit file with paper\n");
        vga_print("  rm FILE    - Delete file\n");
        vga_print("  rmdir DIR  - Delete directory\n");
    }
    else if (strcmp(cmd, "history") == 0) {
        for (int i = 0; i < history_count(); i++) {
            vga_print("  ");
            vga_print_int(i + 1);
            vga_print("  ");
            vga_print(history_get(i));
            vga_print("\n");
        }
    }
    else if (strcmp(cmd, "history clear") == 0) {
        history_clear();
    }
    else if (strcmp(cmd, "heap") == 0) {
        heap_stats();
    }
    else if (strncmp(cmd, "run ", 4) == 0) {
        cmd_run(&cmd[4]);
    }
    else if (strcmp(cmd, "brkf") == 0) {
        brkf_shell_command("");
    }
    else if (strncmp(cmd, "brkf ", 5) == 0) {
        brkf_shell_command(&cmd[5]);
    }
    else if (strcmp(cmd, "ps") == 0) {
        task_print_list();
    }
    else if (strcmp(cmd, "progs") == 0) {
        vga_print("Programs available directly or with run:\n");
        embedded_list();
    }
    else if (strncmp(cmd, "kill ", 5) == 0) {
        int pid = 0;
        for (const char *p = &cmd[5]; *p >= '0' && *p <= '9'; p++) pid = pid * 10 + (*p - '0');
        if (sched_kill(pid) == 0) vga_print("Killed\n");
        else vga_print("No such user process\n");
    }
    else if (strcmp(cmd, "bootinfo") == 0) {
        boot_report();
    }
    else if (strcmp(cmd, "mmio") == 0) {
        paging_print_mmio();
    }
    else if (strcmp(cmd, "mmiotest") == 0) {
        paging_selftest();
    }
    else if (strcmp(cmd, "dmesg") == 0) {
        boot_dmesg();
    }
    else if (strcmp(cmd, "apic") == 0) {
        apic_print_info();
    }
    else if (strcmp(cmd, "lspci") == 0) {
        pci_print_list();
    }
    else if (strcmp(cmd, "ifconfig") == 0) {
        net_print_info();
    }
    else if (strncmp(cmd, "ping ", 5) == 0) {
        uint8_t ip[4];
        if (net_resolve(&cmd[5], ip) != 0) vga_print("Usage: ping A.B.C.D or host name (could not resolve)\n");
        else net_ping(ip);
    }
    else if (strcmp(cmd, "dhcp") == 0) {
        int r = dhcp_start(3, 200);
        if (r == 0) { vga_print("DHCP: got "); net_print_ip(net_ip()); vga_print("\n"); }
        else vga_print(r == -2 ? "Interrupted\n" : "DHCP: no server answered\n");
    }
    else if (strncmp(cmd, "nslookup ", 9) == 0) {
        uint8_t ip[4];
        int r = dns_resolve(&cmd[9], ip);
        if (r == 0) { vga_print(&cmd[9]); vga_print(" -> "); net_print_ip(ip); vga_print("\n"); }
        else vga_print(r == -2 ? "No such host\n" : r == -3 ? "Bad host name\n" : r == -4 ? "Interrupted\n" : "DNS: no answer\n");
    }
    else if (strncmp(cmd, "http ", 5) == 0) {
        cmd_http(&cmd[5]);
    }
    else if (strcmp(cmd, "pmm") == 0) {
        pmm_print_stats();
    }
    else if (strcmp(cmd, "cache") == 0) {
        uint32_t hits, misses, writes;
        fat32_cache_stats(&hits, &misses, &writes);
        vga_print("Disk sector cache (write-through, 256 sectors):\n  Read hits:   ");
        vga_print_int((int)hits);
        vga_print("\n  Read misses: ");
        vga_print_int((int)misses);
        vga_print("\n  Writes:      ");
        vga_print_int((int)writes);
        vga_print("\n");
    }
    else if (strcmp(cmd, "cache clear") == 0) {
        fat32_cache_clear();
        vga_print("Disk cache cleared\n");
    }
    else if (strncmp(cmd, "crashtest ", 10) == 0) {
        crash_test(&cmd[10]);
    }
    else if (strncmp(cmd, "echo ", 5) == 0) {
        vga_print(&cmd[5]);
        vga_print("\n");
    }
    else if (strcmp(cmd, "clear") == 0) {
        vga_clear();
    }
    else if (strcmp(cmd, "info") == 0) {
        vga_print("BrackOS v" BRACKOS_VERSION " Information\n");
        vga_print("========================\n");
        vga_print("OS: BrackOS Experimental Kernel\n");
        vga_print("Arch: x86-64 (Long Mode)\n");
        vga_print("Boot: Multiboot2\n");
        vga_print("VGA: 80x25 text mode\n");
        vga_print("GUI: 1024x768@32bpp VBE\n");
        vga_print("IDT: INITIALIZED\n");
        vga_print("Interrupts: ENABLED (STI)\n");
        vga_print("Timer: IRQ0 (PIT @100Hz)\n");
        vga_print("RTC: CMOS enabled\n");
        vga_print("Filesystem: FAT32 (A: drive)\n");
        vga_print("Editor: Paper text editor\n");
        vga_print("Recovery: Enabled\n");
    }
    else if (strcmp(cmd, "mem") == 0) {
        meminfo_print();
    }
    else if (strcmp(cmd, "cpu") == 0) {
        cpu_print_info();
    }
    else if (strcmp(cmd, "time") == 0) {
        rtc_time_t now = rtc_get_time();
        print_time_component(now.hour);
        vga_print(":");
        print_time_component(now.minute);
        vga_print(":");
        print_time_component(now.second);
        vga_print("\n");
    }
    else if (strcmp(cmd, "date") == 0) {
        rtc_time_t now = rtc_get_time();
        vga_print_int(now.year);
        vga_print("-");
        print_time_component(now.month);
        vga_print("-");
        print_time_component(now.day);
        vga_print("\n");
    }
    else if (strcmp(cmd, "uptime") == 0) {
        uptime_t up = rtc_get_uptime();
        vga_print("Uptime: ");
        vga_print_int(up.days);
        vga_print(" days, ");
        vga_print_int(up.hours);
        vga_print(":");
        print_time_component(up.minutes);
        vga_print(":");
        print_time_component(up.seconds);
        vga_print("\n");
    }
    else if (strncmp(cmd, "sleep ", 6) == 0) {
        int seconds = 0;
        for (size_t i = 6; i < strlen(cmd); i++) {
            if (cmd[i] >= '0' && cmd[i] <= '9') {
                seconds = seconds * 10 + (cmd[i] - '0');
            }
        }
        if (seconds > 0) {
            vga_print("Sleeping ");
            vga_print_int(seconds);
            vga_print(" seconds...\n");
            timer_sleep_ms(seconds * 1000);
            vga_print("Done.\n");
        } else {
            vga_print("Usage: sleep <seconds>\n");
        }
    }
    else if (strcmp(cmd, "ver") == 0) {
        vga_print("BrackOS v" BRACKOS_VERSION " (x86-64)\n");
        vga_print("Timer + RTC + Full Clock Functions\n");
    }
    else if (strcmp(cmd, "credits") == 0) {
        vga_print("BrackOS Credits:\n");
        vga_print("  Creator: BrackOS Team\n");
        vga_print("  Bootloader: GRUB 2.04\n");
        vga_print("  Tools: GCC, Binutils, NASM\n");
        vga_print("  Lua 5.5.1: Copyright (C) 1994-2026 Lua.org, PUC-Rio (MIT license)\n");
        vga_print("    by R. Ierusalimschy, L. H. de Figueiredo, W. Celes - www.lua.org\n");
    }
    else if (strcmp(cmd, "mouse") == 0) {
        vga_print("Mouse Driver Status:\n");
        mouse_state_t state = *mouse_get();
        vga_print("  Position: (");
        vga_print_int(state.x);
        vga_print(", ");
        vga_print_int(state.y);
        vga_print(")\n");
        vga_print("  Buttons: L=");
        vga_print_int(state.left_pressed);
        vga_print(" R=");
        vga_print_int(state.right_pressed);
        vga_print(" M=");
        vga_print_int(state.middle_pressed);
        vga_print("\n");
    }
    else if (strcmp(cmd, "fs") == 0) {
        vga_print("Filesystem Status:\n");
        if (fat32_fs.boot.bytes_per_sector > 0) {
            vga_print("  Type: FAT32\n");
            vga_print("  Sector size: ");
            vga_print_int(fat32_fs.boot.bytes_per_sector);
            vga_print(" bytes\n");
            vga_print("  Cluster size: ");
            vga_print_int(fat32_fs.boot.sectors_per_cluster);
            vga_print(" sectors\n");
            vga_print("  Root cluster: ");
            vga_print_int(fat32_fs.root_dir_cluster);
            vga_print("\n");
        } else {
            vga_print("  Not initialized\n");
        }
    }
    else if (strcmp(cmd, "gui") == 0) {
        gui_mode = 1;
    }
    else if (strcmp(cmd, "settings") == 0 || strncmp(cmd, "settings ", 9) == 0) {
        cmd_settings(cmd + 8);
    }
    else if (strcmp(cmd, "shutdown") == 0) {
        interrupts_disable();
        vga_print("Halting CPU...\n");
        __asm__ volatile("cli; hlt");
    }
    else if (strcmp(cmd, "reboot") == 0) {
        interrupts_disable();
        vga_print("Rebooting...\n");
        for (int i = 0; i < 100; i++) {
            outb(0x64, 0xFE);
        }
        __asm__ volatile("cli; hlt");
    }
    /* Filesystem commands */
    else if (strcmp(cmd, "ls") == 0) {
        fs_ls(0);
    }
    else if (strncmp(cmd, "ls ", 3) == 0) {
        fs_ls(&cmd[3]);
    }
    else if (strcmp(cmd, "cd /") == 0 || strcmp(cmd, "cd A:/") == 0) {
        fs_cd("/");
    }
    else if (strncmp(cmd, "cd ", 3) == 0) {
        fs_cd(&cmd[3]);
    }
    else if (strncmp(cmd, "mkdir ", 6) == 0) {
        fs_mkdir(&cmd[6]);
    }
    else if (strncmp(cmd, "nf ", 3) == 0) {
        fs_nf(&cmd[3]);
    }
    else if (strncmp(cmd, "rm ", 3) == 0) {
        fs_rm(&cmd[3]);
    }
    else if (strncmp(cmd, "rmdir ", 6) == 0) {
        fs_rmdir(&cmd[6]);
    }
    else if (strncmp(cmd, "paper ", 6) == 0) {
        paper_open_file(&cmd[6], current_dir.cluster);
    }
    else if (strncmp(cmd, "repeat ", 7) == 0) {
        int count = 0;
        int i = 7;
        while (cmd[i] >= '0' && cmd[i] <= '9') {
            count = count * 10 + (cmd[i] - '0');
            i++;
        }
        while (i < (int)strlen(cmd) && cmd[i] == ' ') i++;
        
        if (count > 0 && i < (int)strlen(cmd)) {
            char *subcmd = &cmd[i];
            for (int r = 0; r < count; r++) {
                process_command(subcmd);
            }
        }
    }
    else cmd_run(cmd);
}

void gui_mode_loop(void) {
    if (!fb.available) {
        vga_print("GUI: GRUB did not give us a graphics mode (framebuffer unavailable)\n");
        gui_mode = 0;
        return;
    }

    desktop_run();                           /* returns when the user chooses "Exit to text shell" (or presses Esc) */

    gui_mode = 0;
    vga_clear();
}

void shell_loop(void) {
    vga_clear();
    vga_set_color(VGA_COLOR_CYAN, VGA_COLOR_BLACK);
    vga_print("BrackOS v" BRACKOS_VERSION " Shell\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_print("Type 'help' for commands\n\n");

    /* /Settings/OS/system.txt: boot_to_desktop=y opens the desktop right away (Esc or the Start menu comes back here) */
    if (settings_get_bool("OS/system", "boot_to_desktop", 0)) {
        gui_mode = 1;
        gui_mode_loop();
    }

    while (1) {
        char path_display[256];
        fs_get_cwd(path_display);
        vga_print(path_display);
        vga_print("> ");
        
        /* Line editor with cursor movement and command history */
        task_reap_zombies();                  /* collect any exited background tasks */
        readline(cmd_buffer, CMD_BUFFER_SIZE);
        cmd_pos = (int)strlen(cmd_buffer);
        process_command(cmd_buffer);

        if (gui_mode) {
            gui_mode_loop();
        }
    }
}

/* IRQ0 handler - installed by IDT */
void irq0_handler(void) {
    timer_irq_handler();
}

/* Start a user program and wait for it; `run <program>` remains an alias. */
/* "http URL": show the response; non-printable bytes appear as '.' */
typedef struct { size_t shown; } http_view_t;

static int http_view_sink(void *ctx, const uint8_t *d, size_t n) {
    http_view_t *v = ctx;
    char out[65];
    size_t i = 0;
    while (i < n && v->shown < 1500) {
        size_t k = 0;
        while (i < n && k < 64 && v->shown < 1500) {
            uint8_t c = d[i++];
            out[k++] = (c == '\n' || (c >= 32 && c < 127)) ? (char)c : '.';
            v->shown++;
        }
        out[k] = 0;
        vga_print(out);
    }
    return 0;
}

static void cmd_http(const char *url) {
    http_view_t view = {0};
    http_info_t info;
    int r = http_get(url, http_view_sink, &view, &info);
    vga_print("\n");
    if (r == HTTP_E_TLS) { vga_print("TLS: "); vga_print(tls_error()); vga_print("\n"); return; }
    if (r != 0) {
        vga_print("http: ");
        vga_print(r == HTTP_E_URL ? "bad URL (use http://host/path)" : r == HTTP_E_DNS ? "could not resolve host" :
                  r == HTTP_E_CONNECT ? "could not connect" : r == HTTP_E_IO ? "connection failed or timed out" :
                  r == HTTP_E_PROTO ? "bad response" : r == HTTP_E_REDIRECTS ? "too many redirects" : "stopped");
        vga_print("\n");
        return;
    }
    vga_print("HTTP "); vga_print_int(info.status);
    vga_print(", "); vga_print_int((int)info.body_bytes); vga_print(" bytes");
    if (info.redirects) { vga_print(", "); vga_print_int(info.redirects); vga_print(" redirect(s)"); }
    vga_print("\n");
}

static void cmd_run(const char *args) {
    char buf[CMD_BUFFER_SIZE];
    if (strlen(args) >= sizeof(buf)) {
        vga_print("Command is too long\n");
        return;
    }
    strncpy_safe(buf, args, sizeof(buf));
    char *argv[MAX_ARGS];
    int argc = 0;
    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (argc == MAX_ARGS - 1) {
            vga_print("Too many program arguments (maximum ");
            vga_print_int(MAX_ARGS - 1);
            vga_print(")\n");
            return;
        }
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    if (argc == 0) { vga_print("Usage: <program> [arguments] (or run <program> [arguments])\n"); return; }

    int pid = proc_spawn(argv[0], argc, argv, 1);
    if (pid < 0) return;

    input_take_interrupt();                       /* forget any old Ctrl-C */
    int status = 0;
    for (;;) {
        int r = task_wait(pid, &status, 1);
        if (r != 0) { if (r < 0) status = 0; break; }
        if (input_take_interrupt()) {
            vga_print("^C\n");
            sched_kill(pid);
        }
        sched_sleep_ticks(1);                     /* let the program run; look again in 10 ms */
    }
    if (status & 0x7F) {
        vga_print("[terminated by signal ");
        vga_print_int(status & 0x7F);
        vga_print("]\n");
    } else if ((status >> 8) != 0) {
        vga_print("[exit code ");
        vga_print_int((status >> 8) & 0xFF);
        vga_print("]\n");
    }
}

/* Deliberate crashes to check the memory protections (each halts the system) */
static volatile int crash_dummy;
static volatile int crash_limit = -1;      /* never reached: keeps the recursion honest */
static uint8_t crash_data[64];

static int crash_recurse(int depth) {
    volatile char pad[512];
    pad[0] = (char)depth;
    if (depth == crash_limit) return 0;
    return crash_recurse(depth + 1) + pad[0];
}

static void crash_test(const char *what) {
    if (strcmp(what, "null") == 0) {
        crash_dummy = *(volatile int *)0;                 /* read page 0 */
    } else if (strcmp(what, "stack") == 0) {
        crash_dummy = crash_recurse(0);                   /* run off the stack */
    } else if (strcmp(what, "write") == 0) {
        *(volatile uint8_t *)(uintptr_t)crash_test = 0;   /* write to code */
    } else if (strcmp(what, "exec") == 0) {
        ((void (*)(void))(uintptr_t)crash_data)();        /* run data */
    } else {
        vga_print("Usage: crashtest null|stack|write|exec\n");
    }
}

void kmain(uint32_t mbi_addr) {
    serial_init();
    multiboot_init(mbi_addr);

    /* Console first: if GRUB set up a graphics mode (always the case under
     * UEFI) the console draws on the framebuffer from here on; otherwise it
     * uses VGA text mode. Everything is mirrored to the serial port. */
    fb_init();
    vga_init();
    vga_print("BrackOS v" BRACKOS_VERSION " starting\n");
    boot_report();

    /* Report CPU exceptions on screen from now on, instead of rebooting
     * silently on a triple fault. */
    boot_stage("early exception handlers");
    idt_early_init(0);

    /* Protection first: our own GDT/TSS (crash stacks), then tighter page
     * tables (null page, stack guard, W^X). The new GDT has to be live
     * before paging makes the boot-time GDT in the code section read-only. */
    boot_stage("GDT/TSS");
    gdt_init();
    idt_early_init(1);                           /* TSS is live: double faults get their own stack */
    boot_stage("page tables");
    paging_init();

    /* Physical memory from the Multiboot2 map, then a heap carved out of it */
    boot_stage("physical memory + heap");
    pmm_init(mbi_addr);
    {
        /* A full-HD back buffer alone is 8 MB, so try 64 MB, then 16, 4 and 1 MB */
        uint32_t heap_frames = 16384;
        uint64_t heap_phys = 0;
        while (heap_frames >= 256) {
            heap_phys = pmm_alloc_frames(heap_frames);
            if (heap_phys) break;
            heap_frames /= 4;
        }
        if (heap_phys) {
            heap_init((void *)(uintptr_t)heap_phys, (size_t)heap_frames * PMM_FRAME_SIZE);
        } else {
            vga_print("WARNING: no memory available for the kernel heap\n");
        }
    }
    boot_stage("back buffer");
    fb_enable_backbuffer();                      /* needs the heap */

    /* Multitasking: address spaces, SSE for user code, the scheduler (the
     * boot context becomes task 1, "kshell"), and the SYSCALL instruction */
    boot_stage("address spaces, FPU/SSE, scheduler, syscalls");
    vmm_init();
    fpu_init();
    sched_init();
    syscall_init();

    boot_stage("input + keyboard");
    input_init();
    keyboard_init();
    boot_stage("interrupts (IDT + PIC)");
    apic_prepare();                              /* make sure 8259 interrupts can reach the CPU */
    idt_init();
    interrupts_enable();
    
    /* Initialize timer and RTC */
    boot_stage("timer + RTC");
    timer_init();
    pic_enable_irq(0); /* Enable timer interrupt */
    rtc_init();
    
    /* Switch from the legacy PIC to the APIC if the machine supports it */
    if (!multiboot_cmdline_has("noapic")) {
        boot_stage("APIC (ACPI tables, timer calibration)");
        apic_init();
    }
    timer_check();
    if (!timer_alive()) vga_print("WARNING: the timer is not ticking\n");

    recovery_init();

    /* Keyboard and mouse now feed the event queue from their interrupts */
    boot_stage("mouse");
    mouse_init();
    keyboard_enable_irq();
    
    boot_stage("PCI");
    pci_init();
    boot_stage("disks");
    blk_init();
    brkf_boot_mount();

    boot_stage("network");
    net_init();
    if (net_ready()) {
        if (dhcp_start(2, 100) == 0) { vga_print("Network: DHCP gave "); net_print_ip(net_ip()); vga_print("\n"); }
        else vga_print("Network: no DHCP server, using the default address\n");
    }

    boot_stage("FAT32");
    if (fat32_init(0) != 0) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_print("Warning: FAT32 init failed (no disk?)\n");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    }
    
    if (recovery_get_mode() == RECOVERY_SAFE_MODE) {
        recovery_safe_mode();
    }
    
    boot_stage("shell");
    fs_shell_init();
    shell_loop();
    
    __asm__ volatile("cli; hlt");
}
