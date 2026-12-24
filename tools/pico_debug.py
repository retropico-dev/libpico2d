#!/usr/bin/env python3
"""pico_debug.py: keyboard controller and log console for a pico2d device on a serial port.

A window that:
  - shows the device's log (what `tio /dev/ttyACM0` shows), and reconnects by itself when the device
    reboots (launching a core, a crash, a reset);
  - sends the keyboard as the device's buttons, with real presses and releases (a terminal only sends
    characters: keys held by key repeat, no clean release);
  - lists which key does what.

Usage: tools/pico_debug.py [/dev/ttyACM0] [--baud 115200]
Needs Tkinter (Debian/Ubuntu: sudo apt install python3-tk). No other module.

Protocol (see input_pico.cpp): RS (0x1e) + 4 letters 'a'-'p' (4 bits each, most significant first), a
mask of the held buttons, sent on every change and every 100 ms while a button is held. The device drops it 300 ms after the last one. Typing in a
plain terminal (tio) keeps working alongside.
"""
import argparse
import os
import sys
import termios
import time

try:
    import tkinter as tk
    from tkinter import font as tkfont
except ImportError:
    sys.exit('pico_debug.py needs Tkinter: sudo apt install python3-tk')

# button bits, in the device's order (input_pico.cpp: s_buttons, then QUIT)
B1, B2, SELECT, START, UP, DOWN, RIGHT, LEFT, VOL_UP, VOL_DOWN, QUIT = (1 << i for i in range(11))

# keysym -> button. Several keys per button: the terminal ones (1 2 4 5 + - q) and friendlier ones.
KEYS = {
    'Up': UP, 'Down': DOWN, 'Left': LEFT, 'Right': RIGHT,
    'x': B1, 'X': B1, '1': B1, 'KP_1': B1, 'KP_End': B1,
    'z': B2, 'Z': B2, 'w': B2, 'W': B2, '2': B2, 'KP_2': B2, 'KP_Down': B2,
    'Return': START, 'KP_Enter': START, '5': START, 'KP_5': START, 'KP_Begin': START,
    'BackSpace': SELECT, 'Shift_R': SELECT, '4': SELECT, 'KP_4': SELECT, 'KP_Left': SELECT,
    'plus': VOL_UP, 'KP_Add': VOL_UP, 'equal': VOL_UP,
    'minus': VOL_DOWN, 'KP_Subtract': VOL_DOWN,
    'q': QUIT, 'Q': QUIT,
}

LEGEND = [
    ('Arrows', 'D-pad'),
    ('X, 1 (keypad too)', 'B1 (A)'),
    ('Z / W, 2', 'B2 (B)'),
    ('Enter, 5', 'START'),
    ('Backspace / R-Shift, 4', 'SELECT'),
    ('+ / -', 'Volume'),
    ('Q', 'QUIT'),
    ('Enter + Backspace', 'Back to the UI'),
]

NAMES = [(B1, 'B1'), (B2, 'B2'), (SELECT, 'SELECT'), (START, 'START'), (UP, 'UP'), (DOWN, 'DOWN'),
         (LEFT, 'LEFT'), (RIGHT, 'RIGHT'), (VOL_UP, 'VOL+'), (VOL_DOWN, 'VOL-'), (QUIT, 'QUIT')]

BAUDS = {9600: termios.B9600, 57600: termios.B57600, 115200: termios.B115200,
         230400: termios.B230400, 921600: termios.B921600}

MAX_LOG_LINES = 5000

# lines a device prints when it (re)starts: through a debug probe's uart the port stays open across a
# reboot, so the log is how a reboot shows
BOOT_MARKERS = ('BL: starting', 'PicoPlatform:')


def encode(mask):
    return b'\x1e' + bytes(ord('a') + (mask >> s & 15) for s in (12, 8, 4, 0))


class Port:
    """The serial port, opened raw and non-blocking; None while the device is away."""

    def __init__(self, path, baud):
        self.path, self.baud, self.fd = path, baud, None
        self.checked = 0.0

    def open(self):
        try:
            fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        except OSError:
            return False
        try:
            a = termios.tcgetattr(fd)
            a[0] = 0                                    # iflag: raw
            a[1] = 0                                    # oflag
            a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            a[3] = 0                                    # lflag: no echo, no canonical mode
            a[4] = a[5] = BAUDS.get(self.baud, termios.B115200)
            # VMIN 1: "no data" is then an error (EAGAIN), and 0 bytes only mean that the device is gone
            a[6][termios.VMIN], a[6][termios.VTIME] = 1, 0
            termios.tcsetattr(fd, termios.TCSANOW, a)
        except termios.error:
            pass                                        # not a tty (a pipe, a test): use it as is
        self.fd = fd
        return True

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
        self.fd = None

    def read(self):
        """What was received; None when the device is away. A lost device is closed at once: while it is held
        open, Linux gives another name (ttyACM1) to the device that comes back."""
        if self.fd is None:
            return None
        try:
            data = os.read(self.fd, 65536)
            if data:
                return data
        except BlockingIOError:
            if not self.replaced():
                return b''
        except OSError:
            pass
        self.close()                                    # unplugged, or rebooting
        return None

    def replaced(self):
        """The port's file is gone, or is another device's now (looked at twice a second)."""
        now = time.monotonic()
        if now - self.checked < 0.5:
            return False
        self.checked = now
        try:
            a, b = os.stat(self.path), os.fstat(self.fd)
            return (a.st_dev, a.st_ino, a.st_rdev) != (b.st_dev, b.st_ino, b.st_rdev)
        except OSError:
            return True

    def write(self, data):
        if self.fd is None:
            return
        try:
            os.write(self.fd, data)
        except BlockingIOError:
            pass
        except OSError:
            self.close()


class App:
    def __init__(self, root, port):
        self.root, self.port = root, port
        # keys by key code (the physical key): a release can come with another keysym than its press
        # (NumLock or Shift changed meanwhile: KP_1 / KP_End, x / X)
        self.held = {}              # key code -> button, keys down now
        self.stale = set()          # keys held across a device reboot: ignored until released
        self.pending_release = {}   # key code -> after id (X11 key repeat sends release + press pairs)
        self.mask = -1              # last mask sent
        self.last_sent = 0.0
        self.cr = False             # the last read ended with "\r"
        self.partial = ''           # log text after the last newline

        root.title('pico_debug: ' + port.path)
        root.geometry('1000x640')
        mono = tkfont.nametofont('TkFixedFont')

        top = tk.Frame(root)
        top.pack(side=tk.TOP, fill=tk.X)
        self.status = tk.Label(top, text='', anchor='w', font=mono)
        self.status.pack(side=tk.LEFT, padx=6, pady=4)
        self.buttons_label = tk.Label(top, text='', anchor='e', font=mono, fg='#0a0')
        self.buttons_label.pack(side=tk.RIGHT, padx=6)

        body = tk.Frame(root)
        body.pack(fill=tk.BOTH, expand=True)

        side = tk.Frame(body, padx=8, pady=6)
        side.pack(side=tk.RIGHT, fill=tk.Y)
        tk.Label(side, text='Keys', font=(mono.actual('family'), 11, 'bold')).pack(anchor='w')
        for keys, what in LEGEND:
            row = tk.Frame(side)
            row.pack(anchor='w', fill=tk.X, pady=1)
            tk.Label(row, text=keys, font=mono, fg='#05a', width=23, anchor='w').pack(side=tk.LEFT)
            tk.Label(row, text=what, anchor='w').pack(side=tk.LEFT)
        tk.Label(side, text='\nKeys only work while this window\nhas the focus. Select text with the\nmouse, Ctrl+C copies it; Ctrl+L\nclears the log.',
                 justify=tk.LEFT, fg='#666').pack(anchor='w')
        self.autoscroll = tk.BooleanVar(value=True)
        tk.Checkbutton(side, text='Follow the log', variable=self.autoscroll, takefocus=0).pack(anchor='w', pady=6)
        tk.Button(side, text='Copy all', takefocus=0, command=self.copy_all).pack(anchor='w')
        tk.Button(side, text='Save log', takefocus=0, command=self.save_log).pack(anchor='w', pady=4)

        self.log = tk.Text(body, font=mono, bg='#111', fg='#ddd', insertbackground='#ddd', wrap=tk.NONE)
        sb = tk.Scrollbar(body, command=self.log.yview)
        self.log.configure(yscrollcommand=sb.set)
        sb.pack(side=tk.RIGHT, fill=tk.Y)
        self.log.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.log.tag_configure('info', foreground='#e8a33c')
        # keys go to the device wherever the focus is: the log's own bindings come first (they would
        # edit the text) and end the event there, the window-wide ones cover the rest
        # read only (disabled: selection and copy still work); Ctrl shortcuts go on to the text's own
        # bindings (Ctrl+C copies the selection)
        self.log.configure(state=tk.DISABLED)
        self.log.bind('<KeyPress>', lambda e: None if self.on_press(e) == 'ctrl' else 'break')
        self.log.bind('<KeyRelease>', lambda e: self.on_release(e) or 'break')
        # right click menu
        self.menu = tk.Menu(root, tearoff=0)
        self.menu.add_command(label='Copy', command=self.copy_selection)
        self.menu.add_command(label='Copy all', command=self.copy_all)
        self.menu.add_command(label='Save log', command=self.save_log)
        self.menu.add_separator()
        self.menu.add_command(label='Clear', command=self.clear)
        self.log.bind('<Button-3>', self.show_menu)
        root.bind_all('<KeyPress>', self.on_press)
        root.bind_all('<KeyRelease>', self.on_release)
        root.bind('<FocusOut>', lambda e: self.release_all())

        self.connected = False
        self.info('waiting for ' + port.path + '...')
        self.poll()

    # ---- log ----
    def info(self, text):
        self.append('[pico_debug] ' + text + '\n', 'info')

    def append(self, text, tag=None):
        self.log.configure(state=tk.NORMAL)
        self.log.insert(tk.END, text, tag)
        lines = int(self.log.index('end-1c').split('.')[0])
        if lines > MAX_LOG_LINES:
            self.log.delete('1.0', '%d.0' % (lines - MAX_LOG_LINES))
        self.log.configure(state=tk.DISABLED)
        if self.autoscroll.get():
            self.log.see(tk.END)

    def clear(self):
        self.log.configure(state=tk.NORMAL)
        self.log.delete('1.0', tk.END)
        self.log.configure(state=tk.DISABLED)

    def save_log(self):
        path = os.path.abspath(time.strftime('pico_debug_%Y%m%d_%H%M%S.log'))
        try:
            with open(path, 'w') as f:
                f.write(self.log.get('1.0', 'end-1c'))
            self.info('log saved to ' + path)
        except OSError as err:
            self.info('could not save the log: %s' % err)

    def show_menu(self, e):
        has_sel = bool(self.log.tag_ranges('sel'))
        self.menu.entryconfigure('Copy', state=tk.NORMAL if has_sel else tk.DISABLED)
        self.menu.tk_popup(e.x_root, e.y_root)

    def copy_selection(self):
        if self.log.tag_ranges('sel'):
            self.root.clipboard_clear()
            self.root.clipboard_append(self.log.get('sel.first', 'sel.last'))

    def copy_all(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.log.get('1.0', 'end-1c'))

    # ---- keys ----
    def on_press(self, e):
        if e.state & 0x4:                       # Ctrl shortcuts: Ctrl+L here, the others (copy) to Tk
            if e.keysym in ('l', 'L'):
                self.clear()
                return 'break'
            return 'ctrl'
        b = KEYS.get(e.keysym)
        if b is None:
            return
        after = self.pending_release.pop(e.keycode, None)
        if after:
            self.root.after_cancel(after)       # key repeat: the release before it wasn't one
        self.held[e.keycode] = b
        self.send()
        return 'break'

    def on_release(self, e):
        if e.keycode not in self.held:
            return
        # a real release, or one of key repeat's release + press pairs: wait a little to tell
        self.pending_release[e.keycode] = self.root.after(25, self.release, e.keycode)
        return 'break'

    def release(self, keycode):
        self.pending_release.pop(keycode, None)
        self.held.pop(keycode, None)
        self.stale.discard(keycode)
        self.send()

    def release_all(self):
        for after in self.pending_release.values():
            self.root.after_cancel(after)
        self.pending_release.clear()
        self.held.clear()
        self.send()

    def current_mask(self):
        m = 0
        for k, b in self.held.items():
            if k not in self.stale:
                m |= b
        return m

    def send(self, force=False):
        m = self.current_mask()
        now = time.monotonic()
        if m != self.mask or (m and now - self.last_sent >= 0.1) or force:
            self.port.write(encode(m))
            self.mask, self.last_sent = m, now
            names = [n for bit, n in NAMES if m & bit]
            self.buttons_label.config(text=' '.join(names) if names else '')

    # ---- serial ----
    def poll(self):
        if self.port.fd is None and self.port.open():
            self.connected = True
            self.info('connected to ' + self.port.path)
            self.mask = -1
            # keys still held from before (the combo that quit a game): the new firmware would see
            # them as fresh presses (START launching the game again in the UI)
            self.stale.update(self.held)
        data = self.port.read()
        if data is None:
            if self.connected:
                self.info('disconnected (device rebooting?), waiting...')
            self.connected = False
            self.stale.update(self.held)
        elif data:
            text = data.decode('utf-8', 'replace')
            # a line end ("\r\n") can be cut between two reads
            if self.cr and text.startswith('\n'):
                text = text[1:]
            self.cr = data.endswith(b'\r')
            text = text.replace('\r\n', '\n').replace('\r', '\n')
            self.append(text)
            # the device restarted (quitting a game reboots it): keys still held from before would be
            # fresh presses to the new firmware (START + SELECT relaunching, toggling menus...)
            seen = self.partial + text
            if any(m in seen for m in BOOT_MARKERS) and self.held:
                self.stale.update(self.held)
                self.mask = -1
            self.partial = seen[-64:]
        self.send()                             # keep-alive while buttons are held
        self.status.config(text=('connected: ' if self.connected else 'waiting for: ') + self.port.path,
                           fg='#080' if self.connected else '#a00')
        self.root.after(15, self.poll)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('port', nargs='?', default='/dev/ttyACM0', help='serial port (default /dev/ttyACM0)')
    ap.add_argument('--baud', type=int, default=115200, help='baud rate for a real uart (USB ignores it)')
    a = ap.parse_args()
    root = tk.Tk()
    port = Port(a.port, a.baud)
    app = App(root, port)
    try:
        root.mainloop()
    finally:
        app.port.write(encode(0))               # all released
        port.close()


if __name__ == '__main__':
    main()
