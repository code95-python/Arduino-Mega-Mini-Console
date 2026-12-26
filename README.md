# Arduino Mega Mini Console

Arduino sketch for a 15-game console on Arduino Mega 2560.

## Hardware
- Arduino Mega 2560
- OLED SH1106 1.3" 128x64, I2C (0x3C)
- 6 buttons to GND: UP D2, DOWN D3, LEFT D4, RIGHT D5, A D6, B D7
- Passive buzzer on D8

## Libraries
- Adafruit SH110X
- Adafruit GFX Library
- Wire (built-in)
- EEPROM (built-in)

## Build
Open `MegaConsole.ino` in Arduino IDE, select Arduino Mega 2560, upload.

## Memory
- Flash: 53412 B (21%)
- SRAM: 1109 B (13%)

## Games
Snake, Pong, Breakout, Invaders, Asteroids, Blocks, Racer, Flappy, Runner, Frog, Lander, Maze, Mines, 2048, Simon.

## Controls
- Arrows: navigate / move
- A: select / action
- B: back
- Hold B in game: pause / quit
