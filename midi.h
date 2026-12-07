/* FM1 Link - raw USB MIDI for the TrimUI Brick (no extra libraries needed).
 * Talks to the kernel's MIDI devices in /dev/snd directly. */
#ifndef FM1LINK_MIDI_H
#define FM1LINK_MIDI_H

typedef struct {
    char path[96];   /* e.g. /dev/snd/midiC1D0 */
    char name[96];   /* card name from /proc/asound */
    int  card, dev;
} MidiPort;

/* print everything useful about USB and sound devices to stdout (log.txt) */
void midi_diagnostics(void);

/* finds MIDI ports; returns how many (max n). Ports whose name looks like
 * the FM-1 are listed first. */
int  midi_scan(MidiPort *out, int n);

int  midi_open(const MidiPort *p);   /* 1 = ok */
void midi_close(void);
int  midi_is_open(void);
const MidiPort *midi_port(void);

/* send raw bytes; returns 1 on success. Closes the port if the device vanished. */
int  midi_send(const unsigned char *b, int len);
void midi_note_on(int ch, int note, int vel);   /* ch 1-16 */
void midi_note_off(int ch, int note);
void midi_cc(int ch, int cc, int val);
void midi_all_off(void);                        /* channels 1-16 */

/* non-blocking read of incoming bytes; returns count (0 if none) */
int  midi_read(unsigned char *buf, int max);

/* text of the last message sent, for the screen */
const char *midi_last_sent(void);

#endif
