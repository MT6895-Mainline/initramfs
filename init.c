/*
 * XAGA no-libc C init - minimal:
 *   1. mount devtmpfs/proc/sysfs
 *   2. list disks (/dev/sd*)
 *   3. mount nvdata (read-only), copy the WiFi NVRAM blob into the rootfs
 *   4. mount BOOT_PARTITION and switch_root to /sbin/init
 *
 * Build:
 *   aarch64-linux-gnu-gcc -nostdlib -static -fno-stack-protector \
 *       -fno-builtin -ffreestanding -Os -o root/init init.c
 *
 * aarch64 syscall numbers:
 *   mount=40 umount2=39 openat=56 close=57 read=63 write=64 mkdirat=34
 *   chdir=49 chroot=51 nanosleep=101 getdents64=217 execve=221
 */

#ifndef BOOT_PARTITION
#define BOOT_PARTITION "/dev/sdc86"
#endif

/* nvdata partition on xaga (mt6895), see /dev/disk/by-partlabel/nvdata */
#ifndef NVDATA_PARTITION
#define NVDATA_PARTITION "/dev/sdc13"
#endif

/*
 * expdb, see /dev/disk/by-partlabel/expdb.  LK's AEE stage only records the
 * first exception: while the ipanic header there is valid it logs "skip due
 * to expdb has data" and never dumps the next crash.  Stock Android's aee
 * daemon clears it after collecting; nothing in our userspace does, so every
 * WDT/cold reset lost ramoops.  Invalidate the magic (the XAGR log scan does
 * not need the header) so the next reset can be dumped and restored by LK.
 */
#ifndef EXPDB_PARTITION
#define EXPDB_PARTITION "/dev/sdc11"
#endif

/* WiFi NVRAM blob lives on nvdata; the driver requests it from
 * /lib/firmware/mediatek/mt6895/WIFI on the rootfs.
 */
#define NVDATA_WIFI_SRC "/nvdata/APCFG/APRDEB/WIFI"
#define WIFI_DST_INITRAMFS "/lib/firmware/mediatek/mt6895/WIFI"
#define WIFI_DST_ROOTFS "/newroot/lib/firmware/mediatek/mt6895/WIFI"

/* BT address blob is also stored on nvdata; copy it out for the BT driver /
 * userspace to apply before BlueZ starts.
 */
#define NVDATA_BT_ADDR_SRC "/nvdata/APCFG/APRDEB/BT_Addr"
#define BT_ADDR_DST_INITRAMFS "/lib/firmware/mediatek/mt6895/BT_Addr"
#define BT_ADDR_DST_ROOTFS "/newroot/lib/firmware/mediatek/mt6895/BT_Addr"

/*
 * Firmware that is requested after switch_root and so must also be present on
 * the real rootfs (not just the initramfs tmpfs):
 *  - WiFi/connectivity blobs loaded by the deferred mt6895 connectivity
 *    power-on,
 *  - Novatek touchscreen firmware needed at runtime resume.
 * They all ship in the initramfs /lib/firmware; mirror them onto rootfs.
 */
static const char *const ROOTFS_FW_FILES[] = {
    "BT_FW.cfg",
    "soc7_0_ram_bt_1b_t_1_hdr.bin",
    "soc7_0_ram_wmmcu_1b_t_1_hdr.bin",
    "wifi.cfg",
    "conninfra.cfg",
    "soc7_0_ram_mcu_1b_t_1_hdr.bin",
    "WIFI_RAM_CODE_soc7_0_1b_t_1.bin",
    "novatek_nt36672e_l16_fw01.bin",
    "novatek_nt36672e_l16_fw02.bin",
    /* 52-byte RISC-V ELF header the VCP remoteproc expects; without it the
     * VCP never boots and the hardware video encoder/decoder are dead
     * (firmware load for mediatek/mt6895/vcp.img fails with -ENOENT). */
    "mediatek/mt6895/vcp.img",
};

#define AT_FDCWD -100
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_APPEND 0x400
#define O_CREAT 0x40
#define O_TRUNC 0x200
#define O_NONBLOCK 0x800
#define O_CLOEXEC 0x80000

#define MS_RDONLY 1
#define MS_NOSUID 2
#define MS_NOEXEC 8
#define MS_MOVE 0x2000
#define MS_RELATIME 0x200000
#define MS_STRICTATIME 0x1000000

struct timespec {
    long tv_sec;
    long tv_nsec;
};

struct dirent64 {
    unsigned long long d_ino;
    long long d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[];
};

static long ksys(long n, long a, long b, long c, long d, long e)
{
    register long x0 asm("x0") = a;
    register long x1 asm("x1") = b;
    register long x2 asm("x2") = c;
    register long x3 asm("x3") = d;
    register long x4 asm("x4") = e;
    register long x8 asm("x8") = n;
    asm volatile("svc 0"
                 : "+r"(x0)
                 : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x8)
                 : "memory");
    return x0;
}

static long mount_(const char *src, const char *tgt, const char *fstype,
                   unsigned long flags, const void *data)
{
    return ksys(40, (long)src, (long)tgt, (long)fstype, flags, (long)data);
}

static long umount2_(const char *tgt, long flags)
{
    return ksys(39, (long)tgt, flags, 0, 0, 0);
}

static long openat(long dirfd, const char *path, long flags, long mode)
{
    return ksys(56, dirfd, (long)path, flags, mode, 0);
}

static long close_(long fd)
{
    return ksys(57, fd, 0, 0, 0, 0);
}

static long read_(long fd, void *buf, unsigned long len)
{
    return ksys(63, fd, (long)buf, len, 0, 0);
}

static long write_(long fd, const void *buf, unsigned long len)
{
    return ksys(64, fd, (long)buf, len, 0, 0);
}

static long fsync_(long fd)
{
    return ksys(82, fd, 0, 0, 0, 0);
}

static long mkdirat(long dirfd, const char *path, long mode)
{
    return ksys(34, dirfd, (long)path, mode, 0, 0);
}

static long unlinkat_(long dirfd, const char *path, long flags)
{
    return ksys(35, dirfd, (long)path, flags, 0, 0);
}

static long fchownat_(long dirfd, const char *path, unsigned uid, unsigned gid,
                      long flags)
{
    return ksys(54, dirfd, (long)path, uid, gid, flags);
}

static long mknodat_(long dirfd, const char *path, long mode, unsigned dev)
{
    return ksys(33, dirfd, (long)path, mode, dev, 0);
}

static long fchmodat_(long dirfd, const char *path, long mode, long flags)
{
    return ksys(53, dirfd, (long)path, mode, flags, 0);
}

static long sync_(void)
{
    return ksys(81, 0, 0, 0, 0, 0);
}

static long chdir_(const char *path)
{
    return ksys(49, (long)path, 0, 0, 0, 0);
}

static long chroot_(const char *path)
{
    return ksys(51, (long)path, 0, 0, 0, 0);
}

static long nanosleep(const struct timespec *req, struct timespec *rem)
{
    return ksys(101, (long)req, (long)rem, 0, 0, 0);
}

static long getdents64(long fd, void *buf, unsigned long len)
{
    return ksys(217, fd, (long)buf, len, 0, 0);
}

static long execve_(const char *path, const char **argv, const char **envp)
{
    return ksys(221, (long)path, (long)argv, (long)envp, 0, 0);
}

static long ioctl_(long fd, unsigned long req, void *arg)
{
    return ksys(29, fd, (long)req, (long)arg, 0, 0);
}

/* clone(SIGCHLD, ...) is the only fork-like primitive available without libc. */
static long clone_(unsigned long flags, void *stack, int *ptid, int *ctid,
                   unsigned long tls)
{
    return ksys(220, (long)flags, (long)stack, (long)ptid, (long)ctid, tls);
}

static long symlinkat_(const char *target, const char *linkpath)
{
    return ksys(36, (long)target, AT_FDCWD, (long)linkpath, 0, 0);
}

static long exit_(long code)
{
    return ksys(93, code, 0, 0, 0, 0);
}

static long strlen_(const char *s)
{
    long n = 0;
    while (s[n])
        n++;
    return n;
}

/* Concatenate a + b into out (max bytes incl. NUL). */
static void concat(char *out, const char *a, const char *b, long max)
{
    long n = 0;
    long i;

    for (i = 0; a[i] && n < max - 1; i++)
        out[n++] = a[i];
    for (i = 0; b[i] && n < max - 1; i++)
        out[n++] = b[i];
    out[n] = '\0';
}

static int starts_with(const char *s, const char *prefix)
{
    int i;
    for (i = 0; prefix[i]; i++) {
        if (s[i] != prefix[i])
            return 0;
    }
    return 1;
}

static int exists(const char *path)
{
    long fd = openat(AT_FDCWD, path, O_RDONLY, 0);
    if (fd < 0)
        return 0;
    close_(fd);
    return 1;
}

static long g_kmsg_fd = -1;
static long g_log_fd = -1;

/*
 * Every init message goes to both /dev/kmsg and /android/boot.log.  The
 * kernel ring is flooded by the Android boot and the console scrolls it away,
 * so the file is the only reliable trace of how far init got.
 */
static void kmsg(const char *s)
{
    if (g_kmsg_fd >= 0)
        write_(g_kmsg_fd, s, strlen_(s));
    if (g_log_fd >= 0) {
        write_(g_log_fd, s, strlen_(s));
        /* Flush now: a hang is usually followed by a hard power-off. */
        sync_();
    }
}

static void log_reset(void)
{
    if (g_log_fd >= 0) {
        close_(g_log_fd);
        g_log_fd = -1;
    }
    /* O_CLOEXEC: this fd must not leak into init/system_server, which abort
     * on any non-allowlisted descriptor ("JNI FatalError ... Not allowlisted"). */
    g_log_fd = openat(AT_FDCWD, "/mnt/userdata/android/boot.log",
                      O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}

/* Flush and close the trace file before the switch_root hand-off. */
static void log_close(void)
{
    if (g_log_fd >= 0) {
        sync_();
        close_(g_log_fd);
        g_log_fd = -1;
    }
}

/* kmsg(prefix) + decimal value + kmsg(suffix), e.g. "errno=-2\n". */
static void kmsg_num(const char *prefix, long value, const char *suffix)
{
    char buf[64];
    char digits[12];
    int n = 0, i, neg = 0;
    unsigned v;

    if (value < 0) {
        neg = 1;
        v = (unsigned)(-value);
    } else {
        v = (unsigned)value;
    }
    if (v == 0)
        digits[n++] = '0';
    while (v) {
        digits[n++] = (char)('0' + (v % 10));
        v /= 10;
    }

    i = 0;
    while (prefix[i] && i < (int)sizeof(buf) - 16)
        buf[i] = prefix[i], i++;
    if (neg)
        buf[i++] = '-';
    while (n > 0)
        buf[i++] = digits[--n];
    buf[i] = '\0';

    kmsg(buf);
    kmsg(suffix);
}

static void sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000;
    nanosleep(&ts, 0);
}

/* Wait up to ~5s for a block device node to appear. */
static void wait_for_dev(const char *path)
{
    int i;

    for (i = 0; i < 50; i++) {
        if (exists(path))
            return;
        sleep_ms(100);
    }
}

/* Create every directory component of an absolute path (ignore EEXIST). */
static void mkdir_p(const char *path)
{
    char buf[256];
    long n = 0;
    long i;

    if (path[0] != '/')
        return;
    buf[n++] = '/';

    for (i = 1; path[i] != '\0'; i++) {
        if (path[i] == '/') {
            if (n > 1) {
                buf[n] = '\0';
                mkdirat(AT_FDCWD, buf, 0755);
            }
            buf[n++] = path[i];  /* keep the separator */
            continue;
        }
        buf[n++] = path[i];
    }
    if (n > 1) {
        buf[n] = '\0';
        mkdirat(AT_FDCWD, buf, 0755);
    }
}

/* ---------------------------------------------------------------------------
 * Volume-down / ADB recovery mode
 * ------------------------------------------------------------------------- */

#define KEY_VOLUMEDOWN 114
#define KEY_VOLUMEUP 115
#define KEY_BITMAP_BYTES 96
#define EVIOCGKEY(len) \
    (0x80000000UL | ((unsigned long)(len) << 16) | (0x45UL << 8) | 0x18UL)
#define ADBD_PATH "/adbd"

static int streq_(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int itoa10(unsigned v, char *out)
{
    char tmp[12];
    int n = 0, i;

    if (v == 0)
        tmp[n++] = '0';
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    for (i = 0; i < n; i++)
        out[i] = tmp[n - 1 - i];
    out[n] = '\0';
    return n;
}

static void event_path(char *out, long max, const char *base, int idx,
                       const char *suffix)
{
    char num[12];
    int n = itoa10((unsigned)idx, num);
    long p = 0;
    int i;

    for (i = 0; base[i] && p < max - 1; i++)
        out[p++] = base[i];
    for (i = 0; i < n && p < max - 1; i++)
        out[p++] = num[i];
    for (i = 0; suffix[i] && p < max - 1; i++)
        out[p++] = suffix[i];
    out[p] = '\0';
}

static int read_file(const char *path, char *buf, long max)
{
    long fd, n;

    fd = openat(AT_FDCWD, path, O_RDONLY, 0);
    if (fd < 0)
        return -1;
    n = read_(fd, buf, (unsigned long)(max - 1));
    close_(fd);
    if (n < 0)
        return -1;
    buf[n] = '\0';
    return (int)n;
}

static int write_file(const char *path, const char *s)
{
    long fd, n, off, w;

    fd = openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;

    n = strlen_(s);
    off = 0;
    while (off < n) {
        w = write_(fd, s + off, (unsigned long)(n - off));
        if (w <= 0) {
            close_(fd);
            return -1;
        }
        off += w;
    }
    close_(fd);
    return 0;
}

/*
 * Find an input device by name (never by eventN), then read its current key
 * bitmap once.  Used to detect a key already held when init starts.
 */
static int key_pressed_by_name(const char *want, int keycode)
{
    char name[64], path[160], dev[160];
    unsigned char keys[KEY_BITMAP_BYTES];
    int attempt, e, i;

    for (attempt = 0; attempt < 30; attempt++) {
        for (e = 0; e < 32; e++) {
            long fd, rc;

            event_path(path, sizeof(path), "/sys/class/input/event", e,
                       "/device/name");
            if (read_file(path, name, sizeof(name)) <= 0)
                continue;

            for (i = 0; name[i]; i++) {
                if (name[i] == '\n' || name[i] == '\r') {
                    name[i] = '\0';
                    break;
                }
            }
            if (!streq_(name, want))
                continue;

            event_path(dev, sizeof(dev), "/dev/input/event", e, "");
            fd = openat(AT_FDCWD, dev, O_RDONLY, 0);
            if (fd < 0)
                continue;

            for (i = 0; i < KEY_BITMAP_BYTES; i++)
                keys[i] = 0;
            rc = ioctl_(fd, EVIOCGKEY(KEY_BITMAP_BYTES), keys);
            close_(fd);
            if (rc < 0)
                return 0;

            kmsg("CINIT: key bitmap checked for ");
            kmsg(want);
            kmsg("\n");
            return (keys[keycode / 8] &
                    (1u << (keycode % 8))) != 0;
        }
        sleep_ms(100);
    }

    return 0;
}

static int volume_down_pressed(void)
{
    return key_pressed_by_name("mtk-kpd", KEY_VOLUMEDOWN);
}

static int volume_up_pressed(void)
{
    return key_pressed_by_name("mtk-spmi-keys", KEY_VOLUMEUP);
}

static void mkdir_gadget(const char *g, const char *sub)
{
    char path[256];
    concat(path, g, sub, sizeof(path));
    mkdir_p(path);
}

static int write_gadget(const char *g, const char *sub, const char *value)
{
    char path[256];
    concat(path, g, sub, sizeof(path));
    return write_file(path, value);
}

static void copy_wifi_from_nvdata(int copy_rootfs);
static void copy_firmware_to_rootfs(void);
static int copy_file(const char *src, const char *dst);

/*
 * Arch rootfs (BOOT_PARTITION) holds the Android loop images under /android.
 * A /android/bootnext file requests a one-shot Android boot: consume it and
 * boot Android, otherwise fall through to the normal key detection path.
 */
static int bootnext_check(void)
{
    const char *sentinel = "/mnt/userdata/android/bootnext";

    mkdir_p("/mnt/userdata");
    if (mount_(BOOT_PARTITION, "/mnt/userdata", "ext4", 0, 0) != 0) {
        kmsg("CINIT: bootnext: userdata mount failed, normal boot\n");
        return 0;
    }

    if (!exists(sentinel)) {
        kmsg("CINIT: bootnext absent, normal boot\n");
        umount2_("/mnt/userdata", 0);
        return 0;
    }

    /* From here on the Arch rootfs stays mounted, so log there too. */
    log_reset();
    kmsg("CINIT: bootnext: logging to /android/boot.log\n");

    kmsg("CINIT: bootnext found, removing\n");
    if (unlinkat_(AT_FDCWD, sentinel, 0) != 0)
        kmsg("CINIT: bootnext unlink failed\n");
    sync_();
    kmsg("CINIT: bootnext -> Android loop boot\n");
    return 1;
}

/*
 * Clear the expdb ipanic magic so LK's AEE stage is allowed to dump the next
 * exception.  Only the first 4 bytes (magic) are touched: the rest of the
 * partition, including the XAGR snapshots read by read-lastboot-log.sh, stays
 * intact.  The kernel has already consumed the restored pstore image by the
 * time this runs.
 */
static void expdb_invalidate(void)
{
    static const unsigned int zero = 0;
    long fd = -1;
    int i;

    for (i = 0; i < 100; i++) {
        fd = openat(AT_FDCWD, EXPDB_PARTITION, O_WRONLY, 0);
        if (fd >= 0)
            break;
        sleep_ms(100);
    }
    if (fd < 0) {
        kmsg("CINIT: expdb: not found, skip invalidate\n");
        return;
    }

    if (write_(fd, &zero, sizeof(zero)) != (long)sizeof(zero))
        kmsg("CINIT: expdb: invalidate failed\n");
    else
        kmsg("CINIT: expdb: ipanic header invalidated\n");
    fsync_(fd);
    close_(fd);
}

static void adb_recovery(void)
{
    const char *g = "/sys/kernel/config/usb_gadget/g1";
    const char *argv[2] = { ADBD_PATH, 0 };
    const char *envp[4] = {
        "PATH=/bin:/sbin:/usr/bin:/usr/sbin",
        "HOME=/",
        "TERM=linux",
        0,
    };
    char ffs_target[256], ffs_link[256];
    long pid, i;

    kmsg("CINIT: volume up -> ADB recovery\n");

    /* Keep the WiFi/BT NVRAM blobs available to drivers in this initramfs
     * shell, but do not touch /newroot: normal boot is not happening.
     */
    copy_wifi_from_nvdata(0);

    mkdir_p("/sys/kernel/config");
    mount_("configfs", "/sys/kernel/config", "configfs", 0, 0);

    mkdir_gadget(g, "");
    write_gadget(g, "/idVendor", "0x18d1\n");
    write_gadget(g, "/idProduct", "0x4e26\n");

    mkdir_gadget(g, "/strings/0x409");
    write_gadget(g, "/strings/0x409/serialnumber", "xaga-mainline\n");
    write_gadget(g, "/strings/0x409/manufacturer", "LineageOS\n");
    write_gadget(g, "/strings/0x409/product", "adbd\n");

    mkdir_gadget(g, "/configs/c.1/strings/0x409");
    write_gadget(g, "/configs/c.1/strings/0x409/configuration", "adb\n");

    mkdir_gadget(g, "/functions/ffs.adb");
    concat(ffs_target, g, "/functions/ffs.adb", sizeof(ffs_target));
    concat(ffs_link, g, "/configs/c.1/ffs.adb", sizeof(ffs_link));
    symlinkat_(ffs_target, ffs_link);

    mkdir_p("/dev/usb-ffs/adb");
    if (mount_("adb", "/dev/usb-ffs/adb", "functionfs", 0, 0) != 0)
        kmsg("CINIT: functionfs mount failed\n");

    /* adbd creates a pty for interactive `adb shell`; without devpts the
     * shell fails with "failed to create pty master".
     */
    mkdir_p("/dev/pts");
    if (mount_("devpts", "/dev/pts", "devpts",
               MS_NOSUID | MS_NOEXEC, "mode=0620,ptmxmode=0666") != 0)
        kmsg("CINIT: devpts mount failed\n");
    if (!exists("/dev/ptmx"))
        symlinkat_("pts/ptmx", "/dev/ptmx");

    if (!exists(ADBD_PATH)) {
        kmsg("CINIT: /adbd missing, staying in initramfs\n");
        for (;;)
            sleep_ms(60000);
    }

    pid = clone_(17 /* SIGCHLD */, 0, 0, 0, 0);
    if (pid == 0) {
        execve_(ADBD_PATH, argv, envp);
        exit_(127);
    }
    if (pid < 0)
        kmsg("CINIT: clone(adbd) failed\n");

    /* adbd writes the FunctionFS descriptors before it opens ep1/ep2.
     * Only after that is it safe to bind the UDC.
     */
    for (i = 0; i < 100; i++) {
        if (exists("/dev/usb-ffs/adb/ep1"))
            break;
        sleep_ms(50);
    }

    if (write_gadget(g, "/UDC", "11201000.usb0\n") == 0)
        kmsg("CINIT: adb gadget bound to 11201000.usb0\n");
    else
        kmsg("CINIT: failed to bind adb gadget\n");

    kmsg("CINIT: adb recovery ready\n");
    for (;;)
        sleep_ms(60000);
}

/*
 * devtmpfs usually provides /dev/loopN, but create the four nodes we use if
 * CONFIG_BLK_DEV_LOOP_MIN_COUNT or devtmpfs ordering did not.
 */
#define MKNOD_LOOP_MAJOR 7

static void mknod_loop_nodes(void)
{
    char node[32];
    char num[12];
    int i;

    for (i = 0; i < 4; i++) {
        unsigned dev;

        itoa10((unsigned)i, num);
        concat(node, "/dev/loop", num, sizeof(node));
        if (exists(node))
            continue;
        dev = (MKNOD_LOOP_MAJOR << 8) | (unsigned)i;
        mknodat_(AT_FDCWD, node, 060660, dev);
    }
}

/* ---------------------------------------------------------------------------
 * Android loop boot (ported from the former boot-android.sh)
 * ------------------------------------------------------------------------- */

#define MS_REMOUNT 32
#define LOOP_SET_FD 0x4C00
#define LOOP_CLR_FD 0x4C01

#define ANDROID_DIR "/mnt/userdata/android"

static void fatal(const char *what)
{
    const char *argv[2] = { "/bin/sh", 0 };
    const char *envp[3] = {
        "PATH=/bin:/sbin:/usr/bin:/usr/sbin",
        "HOME=/",
        0,
    };

    kmsg("CINIT-ANDROID: ");
    kmsg(what);
    kmsg(" failed, dropping to initramfs shell\n");
    sync_();
    execve_("/bin/sh", argv, envp);
    for (;;)
        sleep_ms(60000);
}

static void mount_or_fatal(const char *src, const char *tgt, const char *fstype,
                           unsigned long flags, const void *data, const char *what)
{
    long ret = mount_(src, tgt, fstype, flags, data);

    if (ret != 0) {
        kmsg("CINIT-ANDROID: mount ");
        kmsg(tgt);
        kmsg_num(" ret=", ret, "\n");
        fatal(what);
    }
}

/*
 * Mounts that the old boot script treated as best-effort.  /newroot/cache is
 * a symlink to /cache in system-as-root, which does not exist yet here, so
 * this can legitimately fail with ENOENT and must not abort the boot.
 */
static void mount_or_log(const char *src, const char *tgt, const char *fstype,
                         unsigned long flags, const void *data)
{
    long ret = mount_(src, tgt, fstype, flags, data);

    if (ret != 0) {
        kmsg("CINIT-ANDROID: mount ");
        kmsg(tgt);
        kmsg_num(" ret=", ret, " (continuing)\n");
    }
}

/* Attach image at path to /dev/loopN. */
static void loop_attach(int idx, const char *img, const char *what)
{
    char node[32];
    char num[12];
    char path[256];
    long img_fd, loop_fd;

    itoa10((unsigned)idx, num);
    concat(node, "/dev/loop", num, sizeof(node));
    concat(path, ANDROID_DIR, "/", sizeof(path));
    concat(path, path, img, sizeof(path));

    img_fd = openat(AT_FDCWD, path, O_RDWR, 0);
    if (img_fd < 0) {
        kmsg("CINIT-ANDROID: cannot open image ");
        kmsg(path);
        kmsg("\n");
        fatal(what);
    }

    loop_fd = openat(AT_FDCWD, node, O_RDWR, 0);
    if (loop_fd < 0) {
        close_(img_fd);
        kmsg("CINIT-ANDROID: cannot open ");
        kmsg(node);
        kmsg("\n");
        fatal(what);
    }

    /* Detach a stale association left over from a previous boot. */
    ioctl_(loop_fd, LOOP_CLR_FD, 0);
    if (ioctl_(loop_fd, LOOP_SET_FD, (void *)img_fd) != 0) {
        close_(img_fd);
        close_(loop_fd);
        kmsg("CINIT-ANDROID: LOOP_SET_FD failed for ");
        kmsg(img);
        kmsg("\n");
        fatal(what);
    }

    close_(img_fd);
    close_(loop_fd);
}

static void android_boot(void)
{
    char msg[160];

    kmsg("CINIT-ANDROID: start\n");

    /* /mnt/userdata may already be mounted by bootnext_check(). */
    mkdir_p("/mnt/userdata");
    if (!exists(ANDROID_DIR))
        mount_or_fatal(BOOT_PARTITION, "/mnt/userdata", "ext4", 0, 0,
                       "userdata mount");
    if (!exists(ANDROID_DIR))
        fatal("android image directory");

    /* Volume-down path reaches here without a log file yet; start one. */
    if (g_log_fd < 0)
        log_reset();

    kmsg("CINIT-ANDROID: attaching loop images\n");
    loop_attach(0, "system.img", "system loop");
    kmsg("CINIT-ANDROID: loop0 = system.img\n");
    loop_attach(1, "vendor.img", "vendor loop");
    kmsg("CINIT-ANDROID: loop1 = vendor.img\n");
    loop_attach(2, "data.img", "data loop");
    kmsg("CINIT-ANDROID: loop2 = data.img\n");
    loop_attach(3, "metadata.img", "metadata loop");
    kmsg("CINIT-ANDROID: loop3 = metadata.img\n");

    /* system is mounted rw only while the firmware/NVRAM helper runs. */
    mkdir_p("/newroot");
    mount_or_fatal("/dev/loop0", "/newroot", "ext4", 0, 0, "system mount");
    kmsg("CINIT-ANDROID: system mounted rw\n");

    copy_wifi_from_nvdata(1);
    copy_firmware_to_rootfs();
    kmsg("CINIT-ANDROID: firmware/NVRAM copied to system\n");

    kmsg("CINIT-ANDROID: remounting system read-only\n");
    mount_(0, "/newroot", 0, MS_REMOUNT | MS_RDONLY, 0);
    mkdir_p("/newroot/vendor");
    mkdir_p("/newroot/data");
    mkdir_p("/newroot/metadata");
    mount_or_fatal("/dev/loop1", "/newroot/vendor", "ext4", MS_RDONLY, 0,
                   "vendor mount");
    mount_or_fatal("/dev/loop2", "/newroot/data", "ext4", 0, 0, "data mount");
    kmsg("CINIT-ANDROID: data mounted\n");

    /* keystore2 runs as early_hal before Android's post-fs-data mkdir. */
    mkdir_p("/newroot/data/misc/keystore");
    fchownat_(AT_FDCWD, "/newroot/data/misc", 1000, 1001, 0);
    fchmodat_(AT_FDCWD, "/newroot/data/misc", 01771, 0);
    fchownat_(AT_FDCWD, "/newroot/data/misc/keystore", 1017, 1017, 0);
    fchmodat_(AT_FDCWD, "/newroot/data/misc/keystore", 0700, 0);

    /* Wi-Fi state has to be clean before Android's wpa_supplicant starts.
     * The daemon creates its per-interface control socket at
     * /data/vendor/wifi/wpa/sockets/wlan0 and only unlinks it on a clean
     * shutdown, so after a reboot while it was running (or after a failed
     * addStaInterface) the next daemon refuses to add wlan0 with
     * "ctrl_iface exists and seems to be in use" and Wi-Fi stays off for the
     * whole boot.  AID_WIFI is 1010. */
    mkdir_p("/newroot/data/vendor/wifi/wpa/sockets");
    fchownat_(AT_FDCWD, "/newroot/data/vendor", 1010, 1010, 0);
    fchownat_(AT_FDCWD, "/newroot/data/vendor/wifi", 1010, 1010, 0);
    fchownat_(AT_FDCWD, "/newroot/data/vendor/wifi/wpa", 1010, 1010, 0);
    fchownat_(AT_FDCWD, "/newroot/data/vendor/wifi/wpa/sockets", 1010, 1010, 0);
    fchmodat_(AT_FDCWD, "/newroot/data/vendor/wifi", 0771, 0);
    fchmodat_(AT_FDCWD, "/newroot/data/vendor/wifi/wpa", 0770, 0);
    fchmodat_(AT_FDCWD, "/newroot/data/vendor/wifi/wpa/sockets", 0770, 0);
    unlinkat_(AT_FDCWD, "/newroot/data/vendor/wifi/wpa/sockets/wlan0", 0);
    kmsg("CINIT-ANDROID: wifi socket dir prepared\n");

    mount_or_fatal("/dev/loop3", "/newroot/metadata", "ext4", 0, 0,
                   "metadata mount");
    kmsg("CINIT-ANDROID: metadata mounted\n");

    mkdir_p("/newroot/proc");
    mount_or_log("proc", "/newroot/proc", "proc", MS_NOSUID | MS_NOEXEC, 0);
    mkdir_p("/newroot/sys");
    mount_or_log("sysfs", "/newroot/sys", "sysfs", MS_NOSUID | MS_NOEXEC, 0);
    mkdir_p("/newroot/sys/fs/selinux");
    mount_or_log("selinuxfs", "/newroot/sys/fs/selinux", "selinuxfs", 0, 0);

    kmsg("CINIT-ANDROID: selinuxfs mounted\n");
    if (!exists("/newroot/sys/fs/selinux/context")) {
        kmsg("CINIT-ANDROID: selinuxfs context node MISSING\n");
        fatal("selinuxfs context");
    }
    if (!exists("/newroot/vendor/etc/selinux/precompiled_sepolicy")) {
        kmsg("CINIT-ANDROID: precompiled vendor policy MISSING\n");
        fatal("vendor sepolicy");
    }

    mkdir_p("/newroot/dev");
    mount_or_log("devtmpfs", "/newroot/dev", "devtmpfs", MS_NOSUID,
                 "mode=0755");

    /* Android expects a writable /cache; system-as-root makes it ro. */
    mkdir_p("/newroot/cache");
    mount_or_log("tmpfs", "/newroot/cache", "tmpfs", MS_NOSUID | MS_NOEXEC,
                 "mode=0770,uid=1000,gid=2000");

    mkdir_p("/newroot/dev/socket");
    mkdir_p("/newroot/dev/dm-user");
    fchmodat_(AT_FDCWD, "/newroot/dev/socket", 0755, 0);
    fchmodat_(AT_FDCWD, "/newroot/dev/dm-user", 0755, 0);
    mkdir_p("/newroot/dev/pts");
    mount_or_log("devpts", "/newroot/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, 0);

    /* first-stage init mount staging areas */
    mkdir_p("/newroot/mnt");
    /* No MS_NOEXEC here: the static switch_root helper is copied into this
     * tmpfs and executed from it. */
    mount_or_log("tmpfs", "/newroot/mnt", "tmpfs", MS_NOSUID,
                 "mode=0755,uid=0,gid=1000");
    mkdir_p("/newroot/mnt/vendor");
    mkdir_p("/newroot/mnt/product");
    mkdir_p("/newroot/debug_ramdisk");
    mount_or_log("tmpfs", "/newroot/debug_ramdisk", "tmpfs",
                 MS_NOSUID | MS_NOEXEC, "mode=0755,uid=0,gid=0");
    mkdir_p("/newroot/second_stage_resources");
    mount_or_log("tmpfs", "/newroot/second_stage_resources", "tmpfs",
                 MS_NOSUID | MS_NOEXEC, "mode=0755,uid=0,gid=0");
    kmsg("CINIT-ANDROID: first-stage mounts ready\n");

    /* The static helper performs MS_MOVE + chroot + exec as PID 1. */
    concat(msg, "/newroot/mnt/", "switch_root", sizeof(msg));
    if (copy_file("/switch_root", msg) != 0)
        fatal("switch_root copy");
    fchmodat_(AT_FDCWD, msg, 0755, 0);

    kmsg("CINIT-ANDROID: switch_root -> selinux_setup\n");
    /* First stage only: stop logging and drop the fd before switching. */
    log_close();
    {
        const char *argv[2] = { msg, 0 };
        const char *envp[3] = {
            "PATH=/bin:/sbin:/usr/bin:/usr/sbin",
            "HOME=/",
            0,
        };
        long ret = execve_(msg, argv, envp);
        kmsg_num("CINIT-ANDROID: execve switch_root ret=", ret, "\n");
    }

    fatal("exec switch_root");
}

/* Copy one file. Returns 0 on success, nonzero on failure. */
static int copy_file(const char *src, const char *dst)
{
    unsigned char buf[4096];
    long fd_in, fd_out, got, w;

    fd_in = openat(AT_FDCWD, src, O_RDONLY, 0);
    if (fd_in < 0)
        return -1;

    fd_out = openat(AT_FDCWD, dst, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd_out < 0) {
        close_(fd_in);
        return -1;
    }

    while ((got = read_(fd_in, buf, sizeof(buf))) > 0) {
        long off = 0;
        while (off < got) {
            w = write_(fd_out, buf + off, got - off);
            if (w <= 0) {
                close_(fd_in);
                close_(fd_out);
                return -1;
            }
            off += w;
        }
    }

    close_(fd_in);
    close_(fd_out);
    return 0;
}

/*
 * Mount nvdata read-only and copy the WiFi NVRAM blob out of it.  The copy on
 * the mounted rootfs (/newroot) is the important one, because the WiFi driver
 * may load only after switch_root and the initramfs tmpfs is gone by then.
 * Also place it in the initramfs tree for any early retry before the pivot.
 */
static void copy_wifi_from_nvdata(int copy_rootfs)
{
    kmsg("CINIT: nvdata: waiting for ");
    kmsg(NVDATA_PARTITION);
    kmsg("\n");
    wait_for_dev(NVDATA_PARTITION);

    mkdirat(AT_FDCWD, "/nvdata", 0755);
    if (mount_(NVDATA_PARTITION, "/nvdata", "ext4", MS_RDONLY, 0) != 0) {
        kmsg("CINIT: nvdata mount failed (continuing without WiFi NVRAM)\n");
        return;
    }

    mkdir_p("/lib/firmware/mediatek/mt6895");
    if (copy_rootfs)
        mkdir_p("/newroot/lib/firmware/mediatek/mt6895");

    if (!exists(NVDATA_WIFI_SRC)) {
        kmsg("CINIT: nvdata WIFI blob not found (continuing)\n");
    } else {
        if (copy_rootfs) {
            if (copy_file(NVDATA_WIFI_SRC, WIFI_DST_ROOTFS) == 0)
                kmsg("CINIT: copied WiFi NVRAM to rootfs\n");
            else
                kmsg("CINIT: failed to copy WiFi NVRAM to rootfs\n");
        }
        if (copy_file(NVDATA_WIFI_SRC, WIFI_DST_INITRAMFS) == 0)
            kmsg("CINIT: copied WiFi NVRAM to initramfs\n");
        else
            kmsg("CINIT: failed to copy WiFi NVRAM to initramfs\n");
    }

    if (!exists(NVDATA_BT_ADDR_SRC)) {
        kmsg("CINIT: nvdata BT_Addr not found (continuing)\n");
    } else {
        if (copy_rootfs) {
            if (copy_file(NVDATA_BT_ADDR_SRC, BT_ADDR_DST_ROOTFS) == 0)
                kmsg("CINIT: copied BT_Addr to rootfs\n");
            else
                kmsg("CINIT: failed to copy BT_Addr to rootfs\n");
        }
        if (copy_file(NVDATA_BT_ADDR_SRC, BT_ADDR_DST_INITRAMFS) == 0)
            kmsg("CINIT: copied BT_Addr to initramfs\n");
        else
            kmsg("CINIT: failed to copy BT_Addr to initramfs\n");
    }

    umount2_("/nvdata", 0);
}

/*
 * Some firmware is only requested after switch_root (WiFi power-on, touch
 * runtime resume), so it must be on the real rootfs, not only in the
 * initramfs tmpfs.  Mirror the blobs from /lib/firmware (initramfs) to
 * /newroot/lib/firmware (rootfs).
 */
static void copy_firmware_to_rootfs(void)
{
    char src[128], dst[128], msg[160];
    int i, nfiles;

    mkdir_p("/newroot/lib/firmware");
    mkdir_p("/newroot/lib/firmware/mediatek/mt6895");
    nfiles = (int)(sizeof(ROOTFS_FW_FILES) / sizeof(ROOTFS_FW_FILES[0]));

    for (i = 0; i < nfiles; i++) {
        concat(src, "/lib/firmware/", ROOTFS_FW_FILES[i], sizeof(src));
        concat(dst, "/newroot/lib/firmware/", ROOTFS_FW_FILES[i], sizeof(dst));

        concat(msg, "CINIT: copying fw ", ROOTFS_FW_FILES[i], sizeof(msg));
        concat(msg, msg, "\n", sizeof(msg));
        kmsg(msg);

        if (copy_file(src, dst) == 0) {
            concat(msg, "CINIT: copied fw ", ROOTFS_FW_FILES[i], sizeof(msg));
            concat(msg, msg, "\n", sizeof(msg));
            kmsg(msg);
        } else {
            concat(msg, "CINIT: failed fw ", ROOTFS_FW_FILES[i], sizeof(msg));
            concat(msg, msg, "\n", sizeof(msg));
            kmsg(msg);
        }
    }

    kmsg("CINIT: firmware mirror done\n");
}

/* Wait up to ~5s for any /dev/sd* to appear, then list them. */
static void list_disks(void)
{
    unsigned char buf[4096];
    long fd, got, off;
    int i, count = 0;

    for (i = 0; i < 50; i++) {
        if (exists("/dev/sda") || exists("/dev/sdb") ||
            exists("/dev/sdc") || exists("/dev/sdd"))
            break;
        sleep_ms(100);
    }

    kmsg("CINIT: disks:\n");
    fd = openat(AT_FDCWD, "/dev", O_RDONLY, 0);
    if (fd < 0) {
        kmsg("CINIT: /dev open failed\n");
        return;
    }

    while ((got = getdents64(fd, buf, sizeof(buf))) > 0) {
        for (off = 0; off < got; off += ((struct dirent64 *)(buf + off))->d_reclen) {
            struct dirent64 *d = (struct dirent64 *)(buf + off);
            char line[64];
            long n = 0, j;

            if (d->d_reclen == 0)
                break;
            if (!starts_with(d->d_name, "sd"))
                continue;
            for (j = 0; d->d_name[j] && n < (long)sizeof(line) - 2; j++)
                line[n++] = d->d_name[j];
            line[n++] = '\n';
            kmsg("CINIT:   ");
            write_(g_kmsg_fd, line, n);
            count++;
        }
    }
    close_(fd);

    if (count == 0)
        kmsg("CINIT: no sd disks found\n");
}

/* Mount BOOT_PARTITION at /newroot, move it over /, and exec /sbin/init. */
static void boot_rootfs(void)
{
    const char *argv[2], *envp[3];

    kmsg("CINIT: mounting ");
    kmsg(BOOT_PARTITION);
    kmsg("\n");

    mkdirat(AT_FDCWD, "/newroot", 0755);
    if (mount_(BOOT_PARTITION, "/newroot", "ext4", 0, 0) != 0) {
        kmsg("CINIT: mount failed\n");
        for (;;)
            sleep_ms(60000);
    }

    /* The WiFi driver is loaded after switch_root, so both the NVRAM blob
     * and the connectivity firmware must be on the real rootfs (not the
     * initramfs tmpfs).  Copy them out now, before we pivot.
     */
    copy_wifi_from_nvdata(1);
    copy_firmware_to_rootfs();

    mkdirat(AT_FDCWD, "/newroot/proc", 0755);
    mount_("proc", "/newroot/proc", "proc", MS_NOSUID | MS_NOEXEC, 0);
    mkdirat(AT_FDCWD, "/newroot/sys", 0755);
    mount_("sysfs", "/newroot/sys", "sysfs", MS_NOSUID | MS_NOEXEC, 0);
    mkdirat(AT_FDCWD, "/newroot/dev", 0755);
    mount_("devtmpfs", "/newroot/dev", "devtmpfs",
           MS_NOSUID, "mode=0755");
    mkdirat(AT_FDCWD, "/newroot/run", 0755);
    mount_("tmpfs", "/newroot/run", "tmpfs",
           MS_NOSUID | MS_NOEXEC, 0);
    mkdirat(AT_FDCWD, "/newroot/tmp", 0755);
    mount_("tmpfs", "/newroot/tmp", "tmpfs",
           MS_NOSUID, 0);
    mkdirat(AT_FDCWD, "/newroot/dev/pts", 0755);
    mount_("devpts", "/newroot/dev/pts", "devpts",
           MS_NOSUID | MS_NOEXEC, 0);

    kmsg("CINIT: switch_root -> /sbin/init\n");
    chdir_("/newroot");
    mount_(".", "/", 0, MS_MOVE, 0);
    chroot_(".");
    chdir_("/");

    argv[0] = "/sbin/init";
    argv[1] = 0;
    envp[0] = "HOME=/";
    envp[1] = "TERM=linux";
    envp[2] = 0;
    execve_("/sbin/init", argv, envp);

    kmsg("CINIT: exec /sbin/init failed\n");
    for (;;)
        sleep_ms(60000);
}

#ifdef ANDROID_FW_HELPER
/*
 * Android boot preparation: perform the same firmware/NVRAM copies that
 * boot_rootfs() does for the normal Arch boot, but target /newroot while the
 * initramfs is still running.  The Android system image is mounted rw by
 * android_boot() for this step.
 */
void _start(void)
{
    g_kmsg_fd = openat(AT_FDCWD, "/dev/kmsg", O_WRONLY | O_CLOEXEC, 0);
    if (g_kmsg_fd < 0)
        g_kmsg_fd = 0;

    kmsg("CINIT-FW: copying firmware and NVRAM to /newroot\n");
    mkdir_p("/newroot/lib/firmware/mediatek/mt6895");
    copy_wifi_from_nvdata(1);
    copy_firmware_to_rootfs();
    kmsg("CINIT-FW: done\n");
    exit_(0);
}
#elif defined(SWITCH_ROOT_HELPER)
/*
 * Tiny PID-1 helper: /newroot is already fully populated.  Move that mount
 * over / and exec Android init, exactly like boot_rootfs() does for Arch.
 * This avoids BusyBox chroot/switch_root and the /newroot path leaking into
 * /proc/self/exe.
 */
void _start(void)
{
    const char *argv[3] = { "/system/bin/init", "selinux_setup", 0 };
    const char *envp[3] = {
        "PATH=/system/bin:/system/xbin",
        "HOME=/",
        0,
    };

    g_kmsg_fd = openat(AT_FDCWD, "/dev/kmsg", O_WRONLY | O_CLOEXEC, 0);
    if (g_kmsg_fd < 0)
        g_kmsg_fd = 0;

    kmsg("CINIT-SWITCH: mount --move /newroot -> /\n");
    if (chdir_("/newroot") != 0) {
        kmsg("CINIT-SWITCH: chdir /newroot failed\n");
        for (;;)
            sleep_ms(60000);
    }

    if (mount_(".", "/", 0, MS_MOVE, 0) != 0) {
        kmsg("CINIT-SWITCH: MS_MOVE failed\n");
        for (;;)
            sleep_ms(60000);
    }

    if (chroot_(".") != 0) {
        kmsg("CINIT-SWITCH: chroot failed\n");
        for (;;)
            sleep_ms(60000);
    }
    chdir_("/");

    kmsg("CINIT-SWITCH: exec /system/bin/init selinux_setup\n");
    execve_("/system/bin/init", argv, envp);

    kmsg("CINIT-SWITCH: exec Android init failed\n");
    for (;;)
        sleep_ms(60000);
}
#else
void _start(void)
{
    mkdirat(AT_FDCWD, "/dev", 0755);
    mount_("devtmpfs", "/dev", "devtmpfs",
           MS_NOSUID | MS_STRICTATIME, "mode=0755");

    mkdirat(AT_FDCWD, "/proc", 0755);
    mount_("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC, 0);

    mkdirat(AT_FDCWD, "/sys", 0755);
    mount_("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NOEXEC, 0);

    g_kmsg_fd = openat(AT_FDCWD, "/dev/kmsg", O_WRONLY | O_CLOEXEC, 0);
    if (g_kmsg_fd < 0)
        g_kmsg_fd = 0;

    /* Make sure /dev/loop0..3 exist before any loop attach. */
    mknod_loop_nodes();

    kmsg("CINIT: minimal init start\n");

    /* Allow LK to dump the next crash to expdb (stock aee does this). */
    expdb_invalidate();

    /* One-shot Android boot request stored on the Arch rootfs. */
    if (bootnext_check())
        android_boot();

    if (volume_up_pressed())
        adb_recovery();

    if (volume_down_pressed())
        android_boot();

    list_disks();
    boot_rootfs();

    /* unreachable */
    for (;;)
        ;
}
#endif
