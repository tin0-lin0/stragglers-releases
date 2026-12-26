"""Voice chat: use the microphone or only listen, which one, a level test and the radio voice."""
import time
import tkinter as tk
from tkinter import ttk

from factions_voice import DEFAULT, Microphones, not_connected, preferences
from stragglers_i18n import translator

TEST_SECONDS = 30   # a forgotten test must not keep the microphone open
BACKGROUND, LEVEL, LOUD = '#17201a', '#c6d58a', '#d98a5a'


class VoicePanel(ttk.Frame):
    def __init__(self, parent, saved, save, *, microphones=None, page=None):
        super().__init__(parent, padding=(18, 14))
        self.tr = tr = translator(parent)
        self.save, self.microphones = save, microphones or Microphones()
        state = preferences(saved)
        self.on, self.radio = tk.BooleanVar(self, state['on']), tk.BooleanVar(self, state['radio'])
        self.microphone, self.names, self.choices, self.timer, self.shown = state['microphone'], None, [], None, 0.0
        self.kept = state   # what the game will really use
        self.playing = self.game_uses_it = False
        self.hint = tk.StringVar(self)
        self.head = ttk.Label(self, text=tr('Voice chat'), font=('Segoe UI', 15, 'bold'))
        self.head.pack(anchor='w')
        self.text(tr('You hear the others in Factions, like on PlayStation. In the lobby everyone hears everyone, in a match only your team. You don’t need to set anything up.'), (2, 10))
        self.on_button = ttk.Checkbutton(self, text=tr('Use my microphone'), variable=self.on, command=self.change)
        self.on_button.pack(anchor='w')
        self.text(tr('While this is off, nobody hears you and your microphone is never opened. You still hear the others.'), (0, 10))
        row = ttk.Frame(self)
        row.pack(fill='x')
        ttk.Label(row, text=tr('Microphone')).pack(side='left', padx=(0, 10))
        self.picker = ttk.Combobox(row, state='readonly', width=52)
        self.picker.pack(side='left')
        self.picker.bind('<<ComboboxSelected>>', lambda _: self.pick())
        self.reload = ttk.Button(row, text=tr('Refresh list'), command=self.refresh)
        self.reload.pack(side='left', padx=8)
        test = ttk.Frame(self)
        test.pack(fill='x', pady=(8, 0))
        self.test = ttk.Button(test, text=tr('Test microphone'), command=self.toggle_test)
        self.test.pack(side='left', padx=(0, 10))
        self.meter = tk.Canvas(test, width=260, height=16, bg=BACKGROUND, highlightthickness=0)
        self.meter.pack(side='left')
        self.bar = self.meter.create_rectangle(0, 0, 0, 16, fill=LEVEL, width=0)
        ttk.Label(self, textvariable=self.hint, wraplength=790).pack(anchor='w', pady=(4, 10))
        self.radio_button = ttk.Checkbutton(self, text=tr('Radio voice'), variable=self.radio, command=self.change)
        self.radio_button.pack(anchor='w')
        self.text(tr('Makes you sound like you are talking over a radio. Everyone who hears you hears it.'), (0, 10))
        self.text(tr('Wear a headset. With loudspeakers, others hear themselves again through your microphone.'), (0, 4))
        self.text(tr('To mute one player or everyone, open the pause menu in the game.'), (0, 4))
        self.text(tr('Players on versions without voice chat neither hear nor send voice.'), (0, 4))
        self.text(tr('Voice travels encrypted through our server, like the rest of the game.'), (0, 4))
        self.text(tr('Changes apply the next time you start the game.'), (6, 0), bold=True)
        self.show()
        # The list is read when somebody looks at it, not at every launcher start. A test ends when the
        # tab is left. Only the tab itself (page) hears that, not a panel in its scroll area.
        page = page or self
        page.bind('<Map>', lambda event: event.widget is page and self.winfo_exists() and self.names is None and self.refresh(), add='+')
        page.bind('<Unmap>', lambda event: event.widget is page and self.winfo_exists() and self.stop_test(), add='+')
        self.bind('<Destroy>', self.close, add='+')

    def text(self, message, space, bold=False):
        ttk.Label(self, text=message, wraplength=790, justify='left',
                  font=('Segoe UI', 9, 'bold') if bold else ('Segoe UI', 9)).pack(anchor='w', pady=space)

    def refresh(self):
        self.stop_test()
        self.names = self.microphones.names()   # None: cannot be asked, so nothing is called missing
        self.show()

    def show_saved(self, saved):
        """Show settings that were saved elsewhere, such as in the welcome window. Saves nothing."""
        self.stop_test()
        self.kept = state = preferences(saved)
        self.on.set(state['on'])
        self.radio.set(state['radio'])
        self.microphone = state['microphone']
        self.show()

    def show(self):
        tr, names = self.tr, self.names or []
        self.choices = [(DEFAULT, tr('Default input device'))] + [(name, name) for name in names]
        missing = self.microphone != DEFAULT and self.microphone not in names
        if missing:
            self.choices.append((self.microphone, tr('{name} (not connected)', name=self.microphone)
                                 if self.names is not None else self.microphone))
        self.picker.configure(values=[label for _, label in self.choices])
        self.picker.current([value for value, _ in self.choices].index(self.microphone))
        if not self.microphones.stream:
            if self.game_uses_it and not self.on.get():
                self.hint.set(tr('The running game keeps using your microphone until you close it.'))
            else:
                self.hint.set(tr('This microphone is not connected. Nobody hears you until it is back.')
                              if self.on.get() and not_connected(self.microphones, self.microphone, self.names) else '')
        self.controls()

    def controls(self):
        on = self.on.get()
        self.picker.state(['!disabled'] if on else ['disabled'])
        self.reload.state(['!disabled'] if on else ['disabled'])
        self.radio_button.state(['!disabled'] if on else ['disabled'])
        self.test.state(['!disabled'] if on and not self.playing else ['disabled'])

    def game_running(self, running):
        """While the game runs, the microphone belongs to it: no test."""
        if running != self.playing:
            self.playing = running
            self.game_uses_it = running and self.kept['on']
            if running:
                self.stop_test()
            self.show()

    def pick(self):
        self.stop_test()
        self.microphone = self.choices[self.picker.current()][0]
        if self.change():
            self.show()

    def change(self):
        if not self.on.get():
            self.stop_test()
        choice = {'on': self.on.get(), 'microphone': self.microphone, 'radio': self.radio.get()}
        try:
            saved = self.save({'voice_chat': choice['on'], 'voice_microphone': choice['microphone'], 'voice_radio': choice['radio']})
        except Exception:   # whatever it was: the old setting still counts
            saved = False
        if saved is False:
            # Never show the microphone as off while the saved setting would still open it.
            self.on.set(self.kept['on'])
            self.radio.set(self.kept['radio'])
            self.microphone = self.kept['microphone']
            self.show()
            self.hint.set(self.tr('This setting could not be saved. Nothing was changed.'))
            return False
        self.kept = choice
        self.show()
        return True

    def toggle_test(self):
        if self.microphones.stream:
            self.stop_test()
            self.show()
            return
        if not self.microphones.start(self.microphone):
            if not_connected(self.microphones, self.microphone, self.names):
                self.show()
                return
            self.hint.set(self.tr('The microphone could not be opened. Check it in the Windows sound and privacy settings.'))
            return
        self.shown, self.until = 0.0, time.monotonic() + TEST_SECONDS
        self.test.configure(text=self.tr('Stop test'))
        self.hint.set(self.tr('Speak normally. The bar should move clearly. Nothing is saved or sent.'))
        self.poll()

    def poll(self):
        if time.monotonic() > self.until:
            self.timer = None
            self.stop_test()
            return
        level = self.microphones.level()
        if level is not None:
            self.shown = max(level, self.shown - 0.06)
        self.meter.coords(self.bar, 0, 0, round(260 * self.shown), 16)
        self.meter.itemconfigure(self.bar, fill=LOUD if self.shown > 0.95 else LEVEL)
        self.timer = self.after(50, self.poll)

    def stop_test(self):
        if self.timer is not None:
            self.after_cancel(self.timer)
            self.timer = None
        if self.microphones.stream:
            self.microphones.stop()
            self.test.configure(text=self.tr('Test microphone'))
            self.hint.set('')
        self.meter.coords(self.bar, 0, 0, 0, 16)

    def close(self, event):
        if event.widget is self:
            if self.timer is not None:
                self.after_cancel(self.timer)
                self.timer = None
            self.microphones.close()
# Stragglers Online changes on 2026-12-26. See CHANGES.md.
