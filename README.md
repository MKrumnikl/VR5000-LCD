# VR5000 LCD Display Replacement
Older Yaesu VR-5000 LCD displays often suffer from loss of vertical LCD lines. Since the original displays are not available on eBay or other sources, we have to create another replacement with available parts. Inspired by *kakiralime* [Youtube video](https://www.youtube.com/watch?v=UIxD9E-iZ5w) I have implemented similar solution. Unfortunately I was unable to contact the author, so I had to re-implement it myself. The difference is in the use of the SPI connection to the TFT display compared to the parallel controlled IPS. The advantage is simpler wiring, but at the cost of slower image transmission on the TFT.

## Hardware
- STM32F407 (on MCUDev black STM32F407VGT6 mini dev board)
- SPI TFT 320x480 with ILI9488

## Update 27.9.2026

The firmware has been significantly extended since the original version of this project (Thanks to AI).

The main improvements are:

- Improved LCD bus capture and packet decoding while keeping the interrupt handler as short as possible.
- More robust parsing of the Yaesu LCD controller communication, including correct handling of command/data transitions and packet termination.
- Added cached/delta rendering of the graphical LCD areas. Only changed columns or individual pixels are redrawn where possible, substantially reducing the amount of data sent to the SPI TFT.
- Added decoding and rendering of the **STEP** seven-segment display.
- Added decoding and rendering of the **BANK** two-digit seven-segment display.
- Added decoding and rendering of the **channel number** display, including its additional multi-segment character shapes.
- Added the original compact **CH** symbol using a reconstructed 11×16 pixel glyph.
- Added support for a number of additional LCD text indicators and symbols.
- Corrected the width of the main frequency/signal display area to match the layout of the original LCD.
- Separated the normal bitmap area from the dedicated BANK/channel area on LCD page 1. This prevents BANK and channel data from being incorrectly rendered as ordinary bitmap pixels.
- Added display-state caching to avoid unnecessary TFT updates and reduce SPI traffic.
- Improved handling of overlapping graphical regions.
- Added serial diagnostics for packet parsing, ring-buffer usage and rendering statistics.
- Refined the placement of BANK and channel indicators to better match the original VR-5000 LCD layout.

The BANK and channel displays required additional reverse engineering. Their data is transferred differently from the normal bitmap area and cannot be interpreted simply as consecutive display pixels. The firmware therefore reconstructs these indicators separately from the regular LCD graphics.

The current implementation has been tested with an STM32F407 running at 168 MHz and an ILI9488 TFT connected over SPI.

The original TODO list below is kept for historical reference. STEP and BANK seven-segment decoding have since been implemented.

# TODO
- Missing some symbols/icons
- ~~Missing decoding of seven-segment displays (step, bank)~~
- Speed improvement (the only non working feature is audio wave display)

Binaries are available in __/build__ directory.

## Construction

MCUDev Black STM32F407VET6 is connected with SPI TFT 320x480 with ILI9488 via J4 pins. Yaesu LCD signals are going to PORTD (D0-D7) to (PD0-PD7), and PD8 - 10 is connected to RD, WR, A and CS signal. Only WR and A is currently used by the firmware. Due to tight timing these signals are also connected to PA0 and PA2, triggering `EXTI0_IRQHandler` and `EXTI2_IRQHandler` interrupt handlers.

![LCD with STM32F407](<img/conn1.jpg?raw=true "Construction display">)
![PCB of VR5000](<img/conn2.jpg?raw=true "Construction board">)

## Demo Screen
More photos can be found in __/img__ directory.

![LCD Screen](<img/vr5000-1.jpg?raw=true "Screen1">)

![LCD Screen](<img/vr5000_fw_v2.jpg?raw=true "New FW with bank/channel">)

