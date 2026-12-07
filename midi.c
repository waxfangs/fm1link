/* FM1 Link - raw USB MIDI via /dev/snd/midiCxDy. See midi.h. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include "midi.h"

static int fd = -1;
static int can_read;
static MidiPort cur;
static char last_sent[64] = "-";

/* overridable for testing on a computer */
static const char *dev_dir(void)  { const char *d = getenv("FM1_DEVDIR");  return d ? d : "/dev/snd"; }
static const char *proc_dir(void) { const char *d = getenv("FM1_PROCDIR"); return d ? d : "/proc/asound"; }

static int read_line(const char *path, char *out, int n)
{
    FILE *f = fopen(path, "r");
    if (!f) { out[0] = 0; return 0; }
    if (!fgets(out, n, f)) out[0] = 0;
    fclose(f);
    int l = (int)strlen(out);
    while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r' || out[l - 1] == ' ')) out[--l] = 0;
    return l > 0;
}

static void dump_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { printf("  (cannot read %s)\n", path); return; }
    char line[256];
    while (fgets(line, sizeof(line), f)) printf("  %s", line);
    fclose(f);
}

void midi_diagnostics(void)
{
    printf("---- sound cards (%s/cards) ----\n", proc_dir());
    char p[512];
    snprintf(p, sizeof(p), "%s/cards", proc_dir());
    dump_file(p);

    printf("---- %s ----\n", dev_dir());
    DIR *d = opendir(dev_dir());
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) if (e->d_name[0] != '.') printf("  %s\n", e->d_name);
        closedir(d);
    } else printf("  (cannot open: %s)\n", strerror(errno));

    printf("---- USB devices ----\n");
    d = opendir("/sys/bus/usb/devices");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char prod[96], man[96], vid[16], pid[16];
            snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/product", e->d_name);
            if (!read_line(p, prod, sizeof(prod))) continue;
            snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/manufacturer", e->d_name); read_line(p, man, sizeof(man));
            snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/idVendor", e->d_name);     read_line(p, vid, sizeof(vid));
            snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/idProduct", e->d_name);    read_line(p, pid, sizeof(pid));
            printf("  %-8s %s:%s  %s / %s\n", e->d_name, vid, pid, man, prod);
        }
        closedir(d);
    } else printf("  (cannot open /sys/bus/usb/devices)\n");

    printf("---- USB port role ----\n");
    d = opendir("/sys/class/usb_role");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char role[32];
            snprintf(p, sizeof(p), "/sys/class/usb_role/%s/role", e->d_name);
            read_line(p, role, sizeof(role));
            printf("  %s: %s\n", e->d_name, role);
        }
        closedir(d);
    } else printf("  (no /sys/class/usb_role)\n");

    printf("---- drivers ----\n");
    const char *mods[] = { "snd_usb_audio", "snd_rawmidi", "snd_seq", "snd_seq_midi" };
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof(p), "/sys/module/%s", mods[i]);
        printf("  %-14s %s\n", mods[i], access(p, F_OK) == 0 ? "loaded" : "not found");
    }
    printf("----\n");
}

static int looks_like_fm1(const char *name)
{
    char l[96]; int i;
    for (i = 0; name[i] && i < 95; i++) l[i] = (char)tolower((unsigned char)name[i]);
    l[i] = 0;
    return strstr(l, "fm-1") || strstr(l, "fm1") || strstr(l, "tonitor") || strstr(l, "vave");
}

int midi_scan(MidiPort *out, int n)
{
    int count = 0;
    DIR *d = opendir(dev_dir());
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && count < n) {
        int c, v;
        if (sscanf(e->d_name, "midiC%dD%d", &c, &v) != 2) continue;
        MidiPort *m = &out[count++];
        m->card = c; m->dev = v;
        snprintf(m->path, sizeof(m->path), "%.60s/%.30s", dev_dir(), e->d_name);
        char p[512], id[48] = "", longname[96] = "";
        snprintf(p, sizeof(p), "%s/card%d/id", proc_dir(), c);
        read_line(p, id, sizeof(id));
        /* /proc/asound/cards: " 1 [FM1            ]: USB-Audio - FM-1" */
        snprintf(p, sizeof(p), "%s/cards", proc_dir());
        FILE *f = fopen(p, "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                int num;
                char *dash = strstr(line, " - ");
                if (sscanf(line, " %d [", &num) == 1 && num == c && dash) {
                    snprintf(longname, sizeof(longname), "%s", dash + 3);
                    int l = (int)strlen(longname);
                    while (l > 0 && (longname[l - 1] == '\n' || longname[l - 1] == ' ')) longname[--l] = 0;
                    break;
                }
            }
            fclose(f);
        }
        snprintf(m->name, sizeof(m->name), "%s", longname[0] ? longname : (id[0] ? id : "unknown"));
    }
    closedir(d);
    /* FM-1-looking ports first */
    for (int i = 0; i < count; i++)
        if (looks_like_fm1(out[i].name)) {
            MidiPort t = out[0]; out[0] = out[i]; out[i] = t;
            break;
        }
    return count;
}

int midi_open(const MidiPort *p)
{
    midi_close();
    fd = open(p->path, O_RDWR | O_NONBLOCK);
    can_read = fd >= 0;
    if (fd < 0) fd = open(p->path, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("midi: cannot open %s: %s\n", p->path, strerror(errno));
        return 0;
    }
    cur = *p;
    printf("midi: opened %s (%s)%s\n", p->path, p->name, can_read ? "" : " [send only]");
    return 1;
}

void midi_close(void)
{
    if (fd >= 0) close(fd);
    fd = -1;
}

int midi_is_open(void) { return fd >= 0; }
const MidiPort *midi_port(void) { return fd >= 0 ? &cur : NULL; }
const char *midi_last_sent(void) { return last_sent; }

int midi_send(const unsigned char *b, int len)
{
    if (fd < 0) return 0;
    int done = 0, tries = 0;
    while (done < len) {
        ssize_t w = write(fd, b + done, (size_t)(len - done));
        if (w > 0) { done += (int)w; continue; }
        if (w < 0 && (errno == EAGAIN || errno == EINTR) && ++tries < 50) { usleep(1000); continue; }
        printf("midi: write failed (%s) - FM-1 unplugged?\n", w < 0 ? strerror(errno) : "0 bytes");
        midi_close();
        return 0;
    }
    return 1;
}

static void send3(int a, int b, int c, const char *desc)
{
    unsigned char m[3] = { (unsigned char)a, (unsigned char)b, (unsigned char)c };
    if (midi_send(m, 3)) {
        snprintf(last_sent, sizeof(last_sent), "%s", desc);
        printf("sent %02X %02X %02X  %s\n", m[0], m[1], m[2], desc);
    }
}

void midi_note_on(int ch, int note, int vel)
{
    char d[48]; snprintf(d, sizeof(d), "ch%d note %d on", ch, note);
    send3(0x90 | ((ch - 1) & 15), note & 127, vel & 127, d);
}

void midi_note_off(int ch, int note)
{
    char d[48]; snprintf(d, sizeof(d), "ch%d note %d off", ch, note);
    send3(0x80 | ((ch - 1) & 15), note & 127, 0, d);
}

void midi_cc(int ch, int cc, int val)
{
    char d[48]; snprintf(d, sizeof(d), "ch%d cc%d = %d", ch, cc, val);
    send3(0xB0 | ((ch - 1) & 15), cc & 127, val & 127, d);
}

void midi_all_off(void)
{
    for (int ch = 1; ch <= 16; ch++) {
        unsigned char m[6] = { (unsigned char)(0xB0 | (ch - 1)), 123, 0,     /* all notes off */
                               (unsigned char)(0xB0 | (ch - 1)), 120, 0 };   /* all sound off */
        if (!midi_send(m, 6)) return;
    }
    snprintf(last_sent, sizeof(last_sent), "all notes off");
    printf("sent all notes off, ch 1-16\n");
}

int midi_read(unsigned char *buf, int max)
{
    if (fd < 0 || !can_read) return 0;
    ssize_t r = read(fd, buf, (size_t)max);
    if (r > 0) return (int)r;
    if (r < 0 && errno != EAGAIN && errno != EINTR) {
        printf("midi: read failed (%s) - FM-1 unplugged?\n", strerror(errno));
        midi_close();
    }
    return 0;
}
