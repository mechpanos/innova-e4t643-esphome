# Innova fan coil with E4T643 on-board control → ESPHome / Home Assistant

Reverse-engineering the **COMM** link between the main board and the touch display of Innova fan coils
that have **no Modbus terminals**, so that they can be read — and controlled — from Home Assistant with an
ESP32 and a handful of cheap parts.

> **Status — milestone 3 reached on 1 December 2026: the board accepts keys sent by the ESP32, and a thermostat
> entity in Home Assistant drives it.**
> Reading has worked since 25 November: an ESP32 running ESPHome decodes the line and publishes room
> temperature, fan speed, the heating/cooling symbols and every key touch to Home Assistant, and all eight
> keys are known. On 1 December the display was unplugged and the ESP32 took its place on the line with one
> transistor. By the end of the evening the board had accepted **seven of the eight keys** from it, and a
> climate entity was setting the target temperature one degree at a time, switching the unit off and on, and
> changing the fan speed.
> **What that is and is not:** one unit, one evening, **display unplugged**. The mode key (heat/cool) has never
> been sent. Display and ESP32 do not yet share the line, so right now it is Home Assistant *or* the touch panel.

This is a work log published while the work is still going on. It is updated at every milestone.
It is not affiliated with or endorsed by Innova.

> ⚠️ **Use at your own risk.** No warranty; you alone are responsible for your appliance's warranty, for any
> damage, and for the safety of people and property. Read the [disclaimer](#disclaimer--read-this-before-you-do-anything) first.

---

## The goal

Some Innova fan coils (AirLeaf family) ship with the on-board **Smart Touch control E4T643**. Unlike the
units with the ESE645/EDA649 or ECA644 controls, these have **no RS485 / Modbus connection** that an
installer can reach: the terminal block is simply not on the board.

| | |
|---|---|
| On-board control | **E4T643** (sold as E4T643II) — 4 fixed fan speeds, thermostat, capacitive touch keys |
| Main board label | `LAE · INN-FR-B20 · N276620D` |
| Touch display | `INN-FR-DU4-A` |
| Link between them | 4-wire cable on the connector marked **`COMM`** |

![The E4T643 touch panel on the fan coil](docs/images/panel-front.jpg)

*The panel. Top row: `−`, `+`, mode (heat/cool), on/off. Bottom row: fan speed auto, night, low, high. Two
digits, and here the heating symbol below them.*

| | |
|---|---|
| ![Main board INN-FR-B20](docs/images/main-board-inn-fr-b20.jpg) | ![Display board INN-FR-DU4-A, rear side](docs/images/display-board-inn-fr-du4-a.jpg) |
| *Main board `INN-FR-B20 · N276620D`. The `COMM` connector is on the right edge, half hidden behind the grey probe cables. There is no RS485 terminal block.* | *The touch display from behind: `INN-FR-DU4-A`, with its 4-pin connector for the COMM cable.* |

What we want, in one sentence: **one source of truth, two views.** Home Assistant sets and shows the
state; the physical touch panel keeps working; and the panel shows whatever was set from Home Assistant,
not a state of its own.

And we want to get there **in a way anyone can repeat**: by sitting on the COMM cable between board and
display with an ESP32, a cable, a transistor and a few resistors — no soldering on the fan coil's board, no
change to its firmware.

## What works today: reading

`esphome/fancoil.yaml` listens to one wire and gives Home Assistant:

| Entity | What it is | Limits |
|---|---|---|
| Room temperature | the value the board sends to the display, with one decimal | the display itself only shows whole degrees |
| Setpoint (last shown) | the setpoint | only known after someone touches a key: the board sends it for 20 s, then goes back to room temperature |
| Fan speed | auto / night / low / high | |
| Heating symbol, Cooling symbol | off / on / blinking | blinking = the unit wants to run but the water is not hot (or cold) enough |
| Mode (last shown) | heating / cooling / automatic changeover | when the demand is satisfied both symbols are off and the frame does not say which mode is selected. While the mode key is held for 10 s it passes through the other mode first |
| Display shows | room temperature / setpoint / off | |
| Unit on | on or off with the on/off key | from whether the frames arrive whole or split in two (PROTOCOL §11); decided after three frames. Seen working on the unit on 26 November, four times |
| Key | which of the 8 keys is being touched right now | |
| Fan running (experimental) | a guess from the yellow wire | optional wire. More than 100 ms of activity per second for 2 s = running, less than 50 ms for 3 s = stopped. One unit, one evening, and a contradiction still open (PROTOCOL §10) |
| Bit 29 (unknown indication) | 0 or 1 | goes to 1 when the unit is switched on with its key, back to 0 at the first setpoint change (six times each way). Nothing visible on the display changes with it; what it is for is not known |
| Yellow bursts per second, Yellow activity (ms per second) | activity on the yellow wire, means over the last minute | optional wire; about 104 bursts and 17–30 ms at rest, 280–400 bursts and 220–270 ms while the fan motor runs |
| Memory recording | state of the on-board recorder (button "Record to memory") | both wires with millisecond timestamps; about 22 s, or about 4 s once the fan starts |
| diagnostics | frames per second, unparsed bursts, line alive, last frame in hex | |

`fancoil.yaml` only listens. The input pin it uses cannot drive a line. It also reads the unit when the
display is unplugged (the frames then have no tail).

![The fan coil's sensors in Home Assistant](docs/images/home-assistant-sensors.png)

*The device page in Home Assistant, 25 November 2026. The unit this was taken from runs a build with Greek
labels; the firmware in this repository is the same decoder with English names. From the top: display shows
room temperature · room temperature 22.0 °C · mode heating · key none · heating symbol **blinking** · cooling
symbol off · fan speed auto · setpoint unknown (nobody had touched a key since boot). The heat source was
off at the time, so the unit was waiting for hot water — hence the blinking symbol. On the right, the last
frame in hex, alternating between two images as the symbol blinks.*

![Room temperature decoded from the line](docs/images/room-temperature-history.png)

*Room temperature as decoded from the line over 90 minutes, in steps of 0.1 °C. The display on the unit
itself shows whole degrees.*

Checks behind this claim:

- The decoder is plain C++ (`esphome/fancoil_decode.h`). The same file is compiled on a PC and run over
  the captures in `captures/`: **75,215 frames, zero differences** against the reference parser in Python.
  You can repeat that with `python3 tools/test_decoder.py captures/*.log.gz`.
- On the ESP32 it keeps up with the line: 31.4 frames per second, no rejected bursts in the first minutes.
- What it published matched what the person standing at the unit reported, key by key, for a session of
  23 key touches (see `captures/README.md`).
- The tail of the eighth key (on/off) was predicted in writing before it was captured, and came out as
  predicted: `0010 0001 0000 0000`.
- The 2b build was run on a PC over the memory recordings before it was flashed: it reports "off" 0.07 s
  after the display goes dark on the line and "on" 0.06 s after it comes back, names the on/off key and
  automatic changeover, and gives no false "off" in the 75,215 frames of the other captures. On the ESP32
  it reads 31.4 frames per second with no unparsed bursts.
- Switching off and on was then exercised on the unit (26 November, four times): "off" 1–2 s after the key
  appears on the line, "on" 2–3 s after the second hold.
- **Not yet exercised on the live unit:** automatic changeover. And "Fan running" has still not been compared
  with what a person hears.

Not yet checked: behaviour over many hours, and more than one physical unit. Everything here comes from
**one fan coil**.

## What works today: writing (experimental)

`esphome/fancoil_tx.yaml` is the same firmware plus a transmitter and a thermostat. With the **display
unplugged**, it makes the part of the frame the display used to make — the tail — and can put a key into it.

| Entity | What it does |
|---|---|
| **Thermostat** (climate) | target temperature, mode off / heat / cool, fan auto / quiet (= night) / low / high, current temperature, and whether the unit is heating, cooling or idle. A small controller presses the keys and releases each one in the frame in which the board reacts. **Seen working:** target up and down one degree at a time (16 steps of 16), off, on, off-then-on at once, all four fan speeds. **Never tried:** heat ↔ cool |
| Controller | what the controller is doing, e.g. `setpoint 23 -> 24` |
| TX send fan auto / night / low / high | send that key for 16 frames (0.5 s). All four have been accepted |
| TX send plus, TX send minus | one step of the setpoint, through the controller |
| TX send on-off | holds the on/off key until the unit changes state, through the controller |
| TX send mode | a 1.75 s hold of the mode key. **Never sent to a board** |
| TX key length (frames) | how long a press of the four fan buttons lasts |
| TX idle tail on every frame | sends the idle tail the display would send. Not needed for a key to be accepted |
| TX stop | stops everything |
| Tail on the line | what the receiver sees after the 56 bits: none / idle / key or other |
| TX status | what was sent in the last 5 s and how many frames it failed to lock onto |
| TX tail start, TX low before the start pulse, TX release earlier, TX pull earlier, TX hold low after a key | timing, in microseconds, adjustable without reflashing |

What the evening of 1 December showed ([PROTOCOL.md](docs/PROTOCOL.md) §13–14):

- Without the display the board keeps sending the same frames, with no tail, and the line still idles high.
  The tail was made entirely by the display.
- With the ESP32's tail falling 910 µs after the start of the data — where the display puts it — the board
  accepted fan night and fan auto **10 times out of 10**, reacting in the 4th to 7th frame as it does with the
  real display.
- With the tail **5 µs later** it accepted none (0 of 5), although the ESP32's own receiver read every one of
  those keys back correctly. Reading your own transmission back proves nothing; only the board's reaction does.
- The transmitter is off at boot and sends only on command.

- A held `+` or `−` repeats: half a second moved the setpoint by 3. The controller therefore releases the key
  the moment the digit changes, and gets exactly one step per press.
- **The board only notices a key being released if an idle tail follows it.** Three presses with short gaps and
  no tail between them counted as one press, and did nothing. With an idle tail in the gaps: 16 presses, 16 steps.
- **While the unit is off its frames are different** (and come in two pieces). The first transmitter could switch
  the unit off and then could not switch it on again. It took two more builds to get that right.

What it did **not** show: the mode key; the limits of the setpoint; more than one evening; a second unit; what
the board does after days without a display. And this is not yet the goal: with the display unplugged there is
no touch panel. Putting both on the line is the next milestone.

## How the link works, briefly

The white wire carries one frame 31 times a second. It is **not** a UART.

```
[pre-pulse 0/2/3 ticks][sync 01010101][ 56 data bits ][ tail ~35 ticks ]
                                        board → display  carries the key being touched
1 tick = 15.89 µs
```

- The 56 bits are a picture of the display: three 7-segment digits, four fan-speed indicators, a heating
  and a cooling symbol, and a flag saying whether the digits are room temperature or setpoint.
- A key touch shows up in the **tail**, before the data bits react. Each of the eight keys has its own
  tail. The tail is made by the display; an ESP32 that makes the same tail "presses keys" (tried for two).
- Some keys act only when held: mode after 1.56 s (heat ↔ cool) and after 10.0 s (automatic changeover on or
  off), on/off after 1.55 s. A bridge will have to hold a tail for hundreds of frames, not just a few.
- The **yellow** wire does not take part: its activity is the same with and without a key. It gets about
  fifteen times busier while the fan motor runs, which makes it look like coupled noise, not data.

Full details, evidence and open questions: **[docs/PROTOCOL.md](docs/PROTOCOL.md)**.

## Roadmap

| | Milestone | State |
|---|---|---|
| 1 | Read the line with ESPHome into Home Assistant | ✅ 25 Nov 2026 |
| 2 | Complete the key dictionary (the on/off key, the long press of the mode key, the frame while the display is off) | ✅ 25 Nov 2026 — the bits of the display-off frame are inferred, not measured |
| 2b | Firmware catches up: display off, automatic changeover, the on/off key by name, bit 29, an experimental "fan running" | ✅ 26 Nov 2026 — runs on the unit; switching off and on was then seen live, automatic changeover not yet |
| 3 | Prove that the board accepts a key tail sent by the ESP32 | ✅ 1 Dec 2026 — fan night and fan auto, 10 of 10, display unplugged. The other six keys and the held keys: not tried |
| 3b | Send the remaining keys (fan low, fan high, `+`, `−`, mode, on/off), including the ones that must be held | ✅ 1 Dec 2026 for all but **mode**, which has never been sent |
| 3c | A `climate` entity that works with the display unplugged | ✅ 1 Dec 2026 — target temperature, off/on, fan speeds; heat ↔ cool untried |
| 4 | Bridge: ESP32 between board and display, both keep working | open — the display's tail has to pass through the ESP32, because a key is an extra *high* tick that cannot be added to a line the display is holding low |
| 5 | The same `climate` entity with the display connected, showing what the panel sets and the other way round | open |
| 6 | Repeat on more units | open |

The fallback that was kept in reserve in case milestone 3 failed — the microcontroller's UART, which needs
soldering — is not needed for now.

## Repository layout

| Path | What |
|---|---|
| `esphome/fancoil.yaml`, `fancoil_decode.h` | the read-only firmware, with raw logging of either wire and a recorder for both |
| `esphome/fancoil_tx.yaml`, `fancoil_tx.h`, `fancoil_ctl.h`, `components/innova_fc/` | the same plus the tail transmitter, the controller that presses keys in a closed loop, and the climate entity (milestone 3). **Writes to the board.** Experimental |
| `esphome/raw_capture.yaml` | firmware that only logs raw pulse durations |
| `tools/` | Python tools that read those logs: frame parser, timeline, key dictionary, per-touch timing, symbol timeline, memory-recording reader, decoder test, transmitter test, a timeline of the transmitter captures, and a simulated board to test the controller against |
| `captures/` | the raw captures everything here is derived from |
| `docs/PROTOCOL.md` | what is known about the link, with the evidence for each claim |
| `docs/HARDWARE.md` | wiring of the read-only tap and of the transmitter, wire colours, safety |
| `docs/JOURNEY.md` | how we got here, including two weeks of a wrong model and what overturned it |

## Try it

To **read**, you need an ESP32 dev board, a resistor (two if you also tap the yellow wire) and access to the
COMM cable. Read **[docs/HARDWARE.md](docs/HARDWARE.md)** first: the line is 5 V logic, and on this cable the
**red wire is ground and the black wire is +5 V**.

```bash
cd esphome
cp secrets.yaml.example secrets.yaml      # then edit it
esphome run fancoil.yaml
```

To **write** — experimental, see above and the disclaimer — you add one NPN transistor and three resistors
(HARDWARE.md, "The transmitter"), unplug the display, and flash `fancoil_tx.yaml` instead. Start with
`fancoil.yaml` and make sure reading is solid first.

Without any hardware you can still explore the captures:

```bash
python3 tools/timeline.py captures/2026-11-25_keys_part2.log.gz 08:46:00
python3 tools/presses.py  captures/2026-11-25_keys_part*.log.gz
python3 tools/symbols.py  captures/2026-11-25_keys_part2.log.gz
python3 tools/rec.py      captures/2026-11-25_recordings_keys.log.gz --frames   # all 8 keys, white and yellow together
python3 tools/test_decoder.py captures/*.log.gz
python3 tools/tx_timeline.py captures/2026-12-01_tx_keys.log.gz              # keys sent by the ESP32: which ones the board accepted
python3 tools/tx_timeline.py captures/2026-12-01_thermostat_1.log.gz         # setpoint steps without and with an idle tail between presses
python3 tools/test_tx.py     captures/2026-12-01_no_display.log.gz           # the transmitter's tail, checked on a PC
python3 tools/test_ctl.py                                                    # the controller against a simulated board
```

## How you can help

- **Do you have the same control (E4T643) or the same board?** A raw capture from a second unit would
  tell us whether the frame is identical across units and firmware versions. `esphome/raw_capture.yaml`
  produces it; please open an issue.
- **Do you recognise the frame format** — sync `01010101`, 56 bits, a reply tail on the same wire, a
  16-bit linear check field that is not a plain CRC? It may be a known display-driver or vendor protocol.
- **Do you know what bit 29 is for?** It flips when the unit is switched on with its on/off key and flips back
  at the first setpoint change. Nothing visible on the display changes with it.
- **Have you ever changed heat ↔ cool on one of these from anything but the panel?** It is the one key this
  project has not dared to send blind.
- **Can you repeat milestone 3 on your unit?** Whether the timing that worked here (the tail falling 910 µs after
  the start of the data, with a 5 µs margin on at least one side) holds on a second board is the most useful
  thing anyone could tell us now.
- **A different Innova control without Modbus terminals?** The approach should carry over; the bit map
  probably will not.

## Disclaimer — read this before you do anything

**Everything in this repository is used entirely at your own risk.**

This is an independent, unofficial hobby project. It is not affiliated with, authorised by or endorsed by
Innova. Product and model names are used only to identify the equipment the notes refer to.

- **No warranty of any kind.** The documents, firmware, tools and captures are provided "as is". Nothing
  here is guaranteed to be correct, complete, or applicable to your unit. All of it comes from **one**
  fan coil; other hardware or firmware revisions may behave differently, including wire colours and pinout.
- **Your appliance's warranty.** Opening the unit, connecting anything to its internal wiring, or changing
  how it is controlled may void the manufacturer's or the installer's warranty. The authors and
  contributors accept no responsibility for that.
- **Damage.** To the maximum extent permitted by law, the authors and contributors are not liable for any
  damage or loss arising from the use or misuse of anything here — to the fan coil or its electronics, to
  other equipment, to the heating or cooling system, or to the building and its contents (including water,
  condensation, frost or overheating damage), nor for any consequential cost.
- **Safety of persons and property.** A fan coil contains mains voltage, a moving fan and hot or cold
  water. Work on it only if you are competent to do so, with the power disconnected, and in line with the
  electrical regulations where you live. If in doubt, use a licensed professional. The authors and
  contributors are not liable for injury, electric shock, fire or any other harm.
- **Not a safety device.** An ESP32, a WiFi network and a home-automation server can all fail. Do not rely
  on anything here for frost protection, overheating protection or any function whose failure could harm
  people or property.
- **You are responsible for checking what you do.** Before connecting anything, verify it yourself on your
  own unit: voltages, wire colours, pin order, and whether what you are about to do is suitable, safe,
  lawful and compatible with your warranty.

Since 1 December 2026 the project also **transmits** to the board (`esphome/fancoil_tx.yaml`). The documents
say exactly what was tried and what happened: seven keys and a thermostat, one unit, one evening. Everything above applies to
that more than to anything else here. A firmware that presses keys on a heating appliance can switch it on,
off, or to a mode you did not intend, when nobody is there to see it.

## License

MIT — see [LICENSE](LICENSE). The Innova manuals referred to in the documents are not included here.
