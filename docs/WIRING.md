# Wiring the paddle (Auto shot)

## Start here: one page per setup

Pick your row, print the page, follow the numbers. Each sheet is complete on
its own: parts, drawing, steps and test.

| Your Apollo | Wiring | Sheet |
|---|---|---|
| **4.3C / 4.3C‑BOX** (ESP32‑S3) | cable only | [**PDF**](wiring/wiring-s3-4.3c.pdf) · [picture](wiring/wiring-s3-4.3c.png) |
| **P4 5" or 4.3"** | opto cable (the usual choice) | [**PDF**](wiring/wiring-p4-5-4.3-opto-cable.pdf) · [picture](wiring/wiring-p4-5-4.3-opto-cable.png) |
| **P4 5" or 4.3"** | [Apollo Link](#apollo-link-optional-p4-boards) board | [**PDF**](wiring/wiring-p4-5-4.3-apollo-link.pdf) · [picture](wiring/wiring-p4-5-4.3-apollo-link.png) |
| **P4 X 8"** | opto cable (the usual choice) | [**PDF**](wiring/wiring-p4-x8-opto-cable.pdf) · [picture](wiring/wiring-p4-x8-opto-cable.png) |
| **P4 X 8"** | [Apollo Link](#apollo-link-optional-p4-boards) board | [**PDF**](wiring/wiring-p4-x8-apollo-link.pdf) · [picture](wiring/wiring-p4-x8-apollo-link.png) |
| **Any P4 above, Link and cables already made** | install only: [Apollo Link](#apollo-link-optional-p4-boards) board | [**PDF**](wiring/install-apollo-link.pdf) · [picture](wiring/install-apollo-link.png) |

The rest of this page is the background: photos, the reasons behind each
part, and what to do when something is off.

## What this does

This is the **optional** hardware step that unlocks **Auto shot** (the
firmware stops the shot at your target weight) and **auto‑flush**. Apollo sits
*in the middle* of the Micra's paddle circuit: the physical paddle switch now
feeds Apollo's sense input, and Apollo's isolated output stands in for the
paddle on the Micra's controller. Nothing else about the machine changes, and
**Shot detect** works fine without any of this.

The paddle circuit itself is low‑voltage (the Micra's controller puts ~5 V on
it), but you will have the machine open — **unplug the Micra first**.

> **Disclaimer:** this is a DIY modification. Done properly it is safe and
> fully reversible, but it is not endorsed by La Marzocco and you do it
> entirely at your own risk.

> **Note:** while this wiring is in place, the paddle works **only through
> Apollo** — with the controller off, unplugged, or missing, flipping the
> paddle does nothing. Because the tap is made with pluggable connectors,
> undoing it is easy: open the top and temporarily reconnect the paddle's
> original connectors to run the machine without Apollo.
> (The optional [Apollo Link](#apollo-link-optional-p4-boards) board at the
> end of this guide removes this caveat on the P4 boards: it hands the paddle back to the
> machine whenever Apollo is off. It does not exist for the S3‑4.3C.)

## Parts

- A **3‑conductor cable** to run between Apollo and the machine — for example
  [this one](https://a.co/d/07cSW1AY), but any 3‑conductor cable works.
- **Bullet connectors** (or your favorite splice) for the in‑machine pigtail,
  so everything stays pluggable and reversible.
- **P4 boards only**: a single‑channel **PC817‑style opto‑isolator module**,
  e.g. [this one](https://a.co/d/03qHqcyM) — anything similar works — plus
  a **1 kΩ resistor** and a **100 nF ceramic capacitor** for the paddle‑sense
  wire (see [the sense RC](#the-sense-rc)). (The S3‑4.3C has isolators built
  in; no module needed.) A **4‑slot**
  [2.54 mm screw‑terminal block](https://a.co/d/0eVdsD4h) that clips onto the
  P4's GPIO header makes the board‑side connection clean and solder‑free —
  three slots on the pins, the fourth holding the two parts.

**Tools:** a wire stripper, a crimper for insulated bullet connectors, a small
screwdriver and a multimeter for the test.

(P4 boards have an optional alternative to the module and the splice: the
[Apollo Link](#apollo-link-optional-p4-boards) board, described at the end
of this guide.)

Although there are **four** connections at the machine end (Micra white,
Micra black, and the two paddle‑switch wires), one 3‑conductor cable is all
you need — **ground is shared**. It just means the ground conductor gets
**two connectors** at the machine end.

## Inside the Micra

Remove the Micra's top panel. Toward the front you'll find a **black loom**
carrying a thin **white** and a thin **black** wire, ending in connectors that
join the paddle switch:

![Micra top open — the black loom](img/wiring/micra-top-loom.jpg)

Two connectors can be temporarily unplugged for easier access to the loom
(arrows):

![Temporarily disconnect these for access](img/wiring/micra-top-disconnect.jpg)

Prepare your cable with bullet connectors, run it into the machine, unplug the
paddle connectors, and wire Apollo in the middle as described below. What
you're looking at:

- The **thin wires** go to the Micra's controller: **white = +5 V**,
  **black = ground**.
- The **thicker wires** go to the physical paddle switch. The paddle
  connectors have no polarity — either direction works.

![Loom pulled up, tapped with bullet connectors](img/wiring/micra-loom-tap.jpg)

## ESP32‑S3‑Touch‑LCD‑4.3C / 4.3C‑BOX (built‑in isolators)

The 4.3C's isolated DI/DO terminal block already contains the opto‑isolators,
so the 3‑conductor cable is the whole job:

| Board terminal | Connects to |
|----------------|-------------|
| **DO0** | Micra **white** (thin wire, controller +5 V) |
| **DI0** | one paddle‑switch wire |
| **GND** | Micra **black** (thin wire) **and** the other paddle‑switch wire (shared) |

Note: use the **GND** terminal for the paddle return, **not DI COM** — DI COM
is internally biased on this board, and the paddle must close DI0 to ground to
be sensed.

A finished 4.3C cable — bare wires for the screw terminals at the board end,
bullet connectors at the machine end (two on the shared ground conductor):

![Finished 4.3C cable](img/wiring/cable-s3.jpg)

## ESP32‑P4 boards (external opto module)

On the P4‑WIFI6‑Touch‑LCD‑5 (and the 4.3), the paddle uses three native pins
that sit **side by side** on the corner of the GPIO header — **GND, GPIO 52,
GPIO 51**, in that order on the silkscreen — so a
[2.54 mm screw‑terminal block](https://a.co/d/0eVdsD4h) clips straight onto
them, no soldering. Use a **4‑slot** block with its fourth pin **bent or cut
off** so it does not enter the header: that slot is where the paddle‑sense
wire lands, and the resistor and capacitor sit in the block with it. The X‑series boxes (7"/8") use the **same three
pins**: on their 40‑pin header one pin column runs GND, IO52, IO51 in a row
near the header's end (per the schematic — the photos below show the 5";
double‑check the silkscreen before clipping on):

![The P4 header corner — GND, 52, 51 in a row](img/wiring/p4-header-pins.jpg)

**Which row of holes?** The two rows of labels are stacked in the same order
as the two rows of holes. GND, 52 and 51 are the labels farther from the
header, and their holes are the row **nearest the labels** (the yellow box).
The row at the board edge is 48, 47, 46.

**On the X 8"** the pins and the rows are the same, but the header runs
vertically and the names start with IO. With the back of the board
facing you and the USB connectors on the left, GND, IO52 and IO51 are at the **top**, again in the holes
nearest the labels.

The cable can run out through a hole in the 3D‑printed backplate. From there,
the opto module provides the isolation, and two small parts in the terminal
block protect the sense pin:

![Apollo P4 → opto module → Micra wiring, with the sense RC](img/wiring/p4-opto-wiring.svg)

In detail:

- **Drive (Apollo → Micra):** Apollo **GPIO 52** → opto module input **IO**,
  and Apollo **GND** → the module's input **GND**. On the output side leave
  **VCC unconnected** ("VCC suspended") so OUT/GND form an isolated dry
  contact: module **OUT** → Micra **white**, module output **GND** → Micra
  **black**. When Apollo raises GPIO 52, the contact closes — exactly like the
  paddle.
- **Sense (paddle → Apollo):** one paddle‑switch wire → Apollo **GND**, the
  other → **slot 4** of the block (the slot with no pin). The **1 kΩ resistor**
  jumpers slot 4 to slot 3 (**GPIO 51**), and the **100 nF capacitor** goes
  from slot 3 to slot 1 (**GND**), its leads reaching past slot 2. Order
  matters: wire → resistor → pin, with the capacitor on the pin's side. The
  physical paddle touches only Apollo, never the Micra, and nothing is
  soldered. (The same two parts work spliced in at the machine end instead,
  resistor in the sense wire and capacitor from its cable side to ground, if
  you prefer the block bare.)
- **Tell the firmware which pins:** **Settings → Micra → Controls → Paddle
  wiring → Opto cable**. Auto (the default) also works; picking the cable makes
  the firmware ignore the Apollo Link pins entirely.
- **If a pin ever fails anyway**, both paddle pins can be remapped per unit
  (no custom build): move the wire to a free header GPIO and run
  `make padsense PIN=<n>` / `make paddrive PIN=<n>` with the board on USB —
  see the manual's "Paddle pin protection & per‑unit remapping" section.

**Building the block.** Phase 1: the 4‑slot block with its fourth header pin
bent clear and the 1 kΩ resistor jumpering the paddle‑wire slot to the
GPIO 51 slot:

![4-slot terminal block, fourth pin bent clear, resistor jumpering the two slots](img/wiring/paddle-resistor-terminal.jpg)

Phase 2, finished: the 100 nF capacitor added from the GPIO 51 slot past
GPIO 52 to GND, and the cable's wires landed:

![Finished terminal block: resistor, capacitor and the cable's wires in the slots](img/wiring/paddle-rc-terminal.jpg)

### The sense RC

The two parts keep the GPIO 51 pin inside its rated range. A mechanical
switch at the end of a long cable rings the pin below ground on every bounce
of the contact as the paddle closes, and the cable can carry other transients
to the pin; both are the kind of thing that can damage a GPIO over time. The
resistor limits what reaches the pin and the capacitor holds the pin steady.
Fit **both**, in that order: a resistor alone only halves the ringing, and a
capacitor alone makes it worse (the switch shorts a charged capacitor through
the cable's inductance). With both, an oscilloscope on the pin shows a clean
fall to zero and nothing beneath it, and the paddle behaves exactly as before.

**Already built this cable without the two parts?** Add them in the block
as above; nothing else changes.

**Plug the block in with the board powered off**, and keep the block's screw
heads covered (a dab of hot glue or a strip of tape) if the back of the
display is ever open: a screw is the pin it clamps.

A finished P4 cable with the opto module spliced in near the machine end
(shown before wrapping the module in heat‑shrink — do wrap it, so nothing can
short out inside the machine; the resistor and capacitor are not in this
photo). Of the cable's conductors, **red + black feed the opto module's
input** — that pair carries Apollo's drive and becomes the Micra's paddle
signal on the isolated side — while **white + the second black** run to the
physical paddle switch:

![Finished P4 cable with inline opto module](img/wiring/cable-p4-opto.jpg)

**Where to tuck the module:** there is empty space below and beside the
hot‑water tap, and it runs cooler than the rest of the machine's interior.
The module sits happily there.

## Bench‑test before installing

The whole cable can be validated before it ever touches the machine. Connect
it to Apollo, power up, and turn on **Settings → Micra → Controls → Wired
paddle**. If a scale is already saved, set the shot mode on Home to **Manual**
for the test: in Shot detect the paddle does not run the timer, and in Shot
detect and Auto shot Apollo refuses a flip while the scale is not connected.
Then:

1. **Touch the two paddle‑sense wires together** — to Apollo that's the
   paddle flipping ON. On a P4 build the opto module's **red LED lights**
   while they're touching.
2. **Meter the Micra side**: with a multimeter in continuity mode across the
   two machine‑side connectors (the ones destined for the Micra's white and
   black), you should read a **closed circuit** while the sense wires touch
   and **open** when you separate them.

That's the whole contract — paddle closed ⇒ Micra‑side contact closed — so if
both steps behave, the install will work. (Touching bare wires together is
a scratchy switch; if Apollo pops a **Paddle disconnected** notice during
this test, that is its paddle breaker reacting to the flicker — tap Reset
and carry on with a cleaner touch.)

## Closing up

Tuck the finished wiring down into the machine, **reconnect any connectors
you unplugged** for loom access, and put the top panel back on.

## Afterwards

With **Wired paddle** on (from the bench test above), the **Auto shot** mode
appears on the Home shot pill and **Auto flush** becomes available. See the
[manual](../MANUAL.md) for what each mode does.

## Apollo Link (optional, P4 boards)

**You do not need this, and it is P4‑only.** The opto cable above is the
simplest way to wire the paddle and it is what most installs use. Apollo
Link is a small open‑hardware board that replaces the opto module and the
DIY splice on the **P4 boards (5, 4.3 and the X boxes)** for people who want
two extra things. **It does not work with the ESP32‑S3‑Touch‑LCD‑4.3C**:
that box has no header pins for it and already has its own isolators, so
its paddle wiring is the three screw‑terminal wires described above and
nothing else.

- **The paddle keeps working without Apollo.** Solid‑state relays on the
  Link wire the paddle straight to the Micra in copper whenever Apollo is
  off, unplugged, rebooting or mid‑update, and hand it to Apollo only while
  Apollo is running. The "paddle works only through Apollo" caveat at the
  top of this page no longer applies.
- **One cable, no USB lead at the display (optional).** The Link itself does
  not need its USB‑C port: Apollo can keep its own power supply. If you do
  plug a USB‑C adapter into the Link, the same 5‑wire cable that carries the paddle also
  powers Apollo through its GPIO header.

Everything about it lives in the repo under
[`hardware/paddle-bridge`](../hardware/paddle-bridge): the KiCad schematic
and layout, a Mouser‑ready BOM and the gerbers to have the board made. It is young — the first boards were built in October 2026 — so
expect rough edges.

**Revisions.** Rev 0.6 (October 2026) is the board in the photos. Rev 0.7
(November 2026) adds an opto‑isolator, a 100 nF capacitor and an ESD diode
on the sense input, for the same reasons as the cable's
[sense RC](#the-sense-rc). The connectors and every wire below are
identical on all revisions, and the firmware cannot tell them apart; a
rev 0.6 board in service keeps working.

**Parts:** the Link board, assembled; two JST PH housings (PHR‑5 for the
Apollo side, PHR‑4 for the machine side) with their crimp contacts; a
5‑conductor 24 AWG cable; optionally, to power Apollo through
the Link, a USB‑C 5 V adapter rated **1.5 A or more** (a
battery unit draws about 1 A while charging; battery‑less, about 0.6 A); and a
2 × 7 plug for the Apollo end of the cable — an IDC plug such as the Omron
XG2A‑1401 with 28 AWG wire lies flat against the board (a 2.54 mm crimp
housing works too, standing taller).

**Extra tools for the Link cables:** a crimper made for small JST PH contacts
(the bullet‑connector crimper does not fit them), and pliers or a small vise
to press the IDC plug shut. Pre‑crimped JST PH leads save buying the crimper.

**Apollo end.** The Link uses a second set of pins at the **5 V end** of the
P4's 40‑pin header (on the 5 and the 4.3 the end nearest the RTC connector, on the X the
bottom end, seen from the back with the USB connectors on the left). The header's
silkscreen prints the GPIO *names*, so the five wires land on:

| wire | header label |
|---|---|
| 5V | **5V** (either of the two) |
| GND | **GND** (the one beside 5V, or the one beside 2) |
| DRV | **3** (GPIO 3) |
| SENSE | **5** (GPIO 5) |
| CTRL | **4** (GPIO 4) |

Those sit inside a 2 × 7 rectangle at the very end of the header. The holes
nearest the labels are **4 … 3V3** and the holes at the board edge are
**GND … 5V** (the labels are stacked in the same order as the holes), so a 14‑way IDC plug (Omron XG2A‑1401)
covers them in one go; the other positions in the block stay unwired, since
they carry the I2C bus (**SCL**, **SDA**), the console UART (**37**, **38**),
**2** and 3.3 V. The corner pins the opto cable uses (**GND / 52 / 51**) stay
free. Either cable works on any P4 unit: **Settings → Micra → Controls →
Paddle wiring** names the one in use (Auto, the default, watches both).

![Apollo Link plug on the 5 V end of the P4 header](img/wiring/link-apollo-header.jpg)

**Link end.** J1 (marked *APOLLO*) takes the five wires in the order on its
silkscreen: GND, 5V, DRV, SENSE, CTRL. J2 (marked *Micra: paddle tap*)
goes to the machine: **P1** and **P2** to the two paddle‑switch wires,
**MW** and **MB** to the Micra's white and black. The USB‑C port marked
*PWR* is the optional 5 V supply for Apollo; leave it empty if Apollo has its
own. Fit the 5V wire either way: from rev 0.7 the sense input runs from it.

**The green LED** means *Apollo has the paddle*. Apollo switches it on a
few seconds into every boot and keeps it on for as long as the firmware is
running, whatever the **Wired paddle** setting — so with Apollo up it should
simply always be lit. Dark means the paddle is wired to the Micra in copper:
Apollo is off, unplugged, mid‑update, or the Apollo‑end plug isn't seated on
the right pins. It says nothing about shots; it doesn't flicker with the
paddle.

![Apollo Link with its cables: machine side, paddle, USB power, Apollo](img/wiring/link-connections.jpg)

**Battery units:** whether a fitted battery charges from the Link depends on
the board. On the **X 8"** it does — measured: 4.93 V at 1.0 A at the Link's
input while running and charging. On the **P4‑5 and P4‑4.3** it does
**not**: header power does not reach their charger, so a battery there
charges only from the board's own USB‑C. Size the adapter for the charging
case regardless (see Parts); battery‑less units draw about 0.6 A.


### Bench‑test the Link

Same idea as the opto cable, but the Link has a second thing to prove: that
the paddle works *without* Apollo. Set up with a multimeter in continuity
mode across the two **Micra‑side** wires (the ones for MW and MB), and use
the two **paddle** wires (P1 and P2) touched together as the paddle.

1. **Apollo off.** Leave the Link's USB‑C empty and Apollo unplugged from
   the Link's *APOLLO* connector (or simply powered down). Touch P1 to
   P2: the meter must read **closed**, and the Link's green LED stays
   **dark**. That is the paddle reaching the Micra in copper — the machine
   would work exactly as stock.
2. **Apollo on.** Plug Apollo into the Link and power Apollo from its own
   USB‑C. The green LED comes **on**: Apollo owns the paddle. Turn on
   **Settings → Micra → Controls → Wired paddle**, and with a scale saved set
   the shot mode on Home to **Manual** for the test. The LED alone does not
   prove the plug: rotated 180°, its CTRL wire sits on 5 V and the LED lights too.
3. **Paddle through Apollo.** Touch P1 to P2 again: the **shot timer on the
   Home screen starts** (Apollo saw the paddle) and the meter reads
   **closed** again — but this time Apollo closed the Micra line itself.
   Separate the wires: the timer stops and the meter opens. A meter that reads
   closed all the time means a rotated plug.
4. **Optional: power through the Link.** Only once steps 1 to 3 pass, unplug
   Apollo's own USB‑C and plug the adapter into the Link: Apollo boots from
   the cable.

If they all behave, the install will work, and so will the machine on the
days Apollo is unplugged.

### Installing it

**Plug in the Link's USB power only after verifying the wiring.** Connect
everything else — the plug on Apollo, the paddle and Micra wires on J2 — with
Apollo running from its own USB‑C or battery and the Link's *PWR* port empty.
Check that it works: the green LED is lit, and flipping the paddle starts the
shot timer (or pops the Wired‑paddle reminder if that switch is off). If
you'd rather not involve the machine yet, a multimeter in continuity mode
across the MW and MB wires stands in for the Micra: it reads closed while the
paddle is on, and the timer still runs. Only then plug the adapter into the
Link, if you are using one (unplug Apollo's own USB‑C first). A working Link proves every wire landed on the right pin *before* the
adapter's 5 V goes through it; the Apollo end is a plain 2 × 7 plug with
nothing to stop it going in rotated, and a rotated plug with power behind it
can destroy the P4. Without that power it can't.

Set **Settings → Micra → Controls → Paddle wiring → Apollo Link** so the
firmware reads only the Link's pins (Auto, the default, watches both sets and
works too). Mount the Link where you would mount the opto module — low in the machine,
away from the brew head (the relays are rated to 85 °C) — then close up and
set **Wired paddle** exactly as in the sections above. Everything in the
manual about Auto shot, auto‑flush and cleaning applies unchanged; the only
visible difference is that the paddle keeps working when Apollo is off.

### If something's off

| What you see | Likely cause | Do |
|---|---|---|
| The pump runs the moment Apollo boots, no paddle touched | The plug is rotated 180° (the DRV wire is on a 5 V pin) | Unplug the Apollo end, turn it around |
| Green LED dark while Apollo is running | The plug is shifted along the header, or the J1 wires are in the wrong order | Re‑seat it flush with the 5 V end of the header, covering its last seven pairs; check J1 reads GND, 5V, DRV, SENSE, CTRL |
| LED lit, paddle flips do nothing on Apollo | SENSE not on GPIO 5, or P1/P2 not on the paddle wires (rev 0.7: U4 or D2 fitted backwards) | Check the plug position and the J2 wires |
| Touch or sound stops while the Link is plugged in | A wire landed on SCL/SDA — the plug is rotated | Unplug it; nothing is damaged without the Link's power |
| Apollo runs from its own USB but not from the Link | 5V/GND not on the 5V/GND pins, or the PTC has tripped | Fix the plug; a tripped PTC resets by itself once the adapter is unplugged |
| "USB power" shown but a fitted battery never charges (P4‑5 / P4‑4.3) | Expected on those boards — header power does not reach their charger (the X 8" does charge from the Link, see above) | Charge from Apollo's own USB‑C |
