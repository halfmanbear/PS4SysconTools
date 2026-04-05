PS4 Syscon Tools By Abkarino & EgyCnq:
=======================================
PS4 Syscon Tools is a free solution (software & hardware) that allow you to manipulate original PlayStation 4 Syscon chip (Renesas RL78/G13).
It consists of 2 projects:
- PS4 Syscon Tools (PC client to allow you to control your PS4 Syscon Flasher hardware).
- PS4 Syscon Flasher (Hardware flasher based currently on Teensy++ 2.0 - Teensy 3.1/3.2 - Teensy 4.0 - Teensy 4.1).

Features:
=======================================
- Syscon Flash Dumps: 
  -  Full (<50 sec). 
  -  Partial (dump any specific block or block range).
  -  NVS/SNVS only.  
Note : the read process here not use the infinty loop method that continue to dump the whole memory content and pass it to TOOL0 like some other tools we use more effecient way that can read immediately any block you want.  

- Syscon Flash Write: 
  - Full (<1.5 min). 
  - Partial (write any specific block or block range). 
  - NVS/SNVS only.    


- Syscon Flash Erase: 
  - Full (<4.3 sec). 
  - Partial (erase any specific block or block range).

- Enable Syscon Debug mode: 
	- Allow you to only connect 3 wires to read/write your syscon by enabling OCD flag.
	
- Get Syscon Firmware Dump Info:
	- Allow you to validate your syscon dump and get its firmware info (version, hash, debug mode status, magic validation).
	
Note : 	The process done on the fly so no need to dump the entire syscon and apply the patch then rewrite like some other tools.

Requirements:
=======================================
What you will need ?

- Teensy++ 2.0, Teensy 3.1/3.2, Teensy 4.0 or Teensy 4.1. 
- (100 to 200)~ ohm resistor. 
- wires. 
- LQFP 64 - 100 Socket Adapter (Optional) 
- Soldering skills (Mandatory).

Teensy 3.1/3.2 Notes:
=======================================
The Teensy 3.1/3.2 (MK20DX256, ARM Cortex-M4 @ 72 MHz) is a great choice:
- Native 3.3 V I/O matches the PS4 Syscon RL78/G13 voltage directly (no level-shifter needed).
- 64 KB SRAM is more than enough to buffer a full 1 KB flash block.
- Firmware source code is included so you can compile and flash it yourself:
    HW/Teensy 3.1-3.2/PS4SysconFlasher_Teensy_3.1_3.2_v2.03/
        PS4SysconFlasher_Teensy_3.1_3.2_v2.03.ino

Build instructions for Teensy 3.1/3.2 firmware:
1. Install Arduino IDE (>= 1.8) and Teensyduino (>= 1.57).
2. Open the .ino file above in Arduino IDE.
3. Select board: Tools -> Board -> Teensy 3.2 / 3.1
4. Select USB type: Tools -> USB Type -> Serial
5. Select CPU speed: Tools -> CPU Speed -> 72 MHz
6. Click Upload (Sketch -> Upload).

Wiring for Teensy 3.1/3.2:
  Pin 1 (TX1) --[150 ohm]--+-- Syscon TOOL0
  Pin 0 (RX1) -------------+
  Pin 6                  ----- Syscon nRESET
  GND                    ----- Syscon GND
  3.3V                   ----- Syscon VCC (standalone only)

See Diagrams/Teensy 3.1-3.2/WIRING.txt for full details.

Connection Digrams:
=======================================
Please refer to diagrams directory to check the wiring digram for your hardware.

Usage - Tutorial:
=======================================
Please refer to PS4 Syscon Tool Tutorial on the following link:
https://www.youtube.com/watch?v=Abu-M_z_I-c&t=11s

Creadit:
========================================
- droogie (https://twitter.com/droogie1xp):
	For early syscon investigations & identifying original Syscon chip arch.
	
- fail0verflow (https://twitter.com/fail0verflow):
	For initial Writeup on the syscon attack, actually without their blog we will not be able to do any syscon hacks.
	
- wildcard (https://twitter.com/VVildCard777):
	For first public implementation for the Syscon glitcher that allow us to dump our Syscon flash and also for helping us a lot during this project development.

- DarkNESmonk:
	For original SysGlitch for Arduino.
	
For Updates and Release Info:
=========================================
Please follow us on twitter:	
- Abkarino (https://twitter.com/AbkarinoMHM)
- EgyCnq (https://twitter.com/EgyCnq)

As well as subscribe to our Youtube channle for more info and tutorials:

- https://www.youtube.com/@AbkarinoMHM

Donations:
=========================================
If you like our work and want to support us to get a new hardware to port our code to it or to be able to buy some damaged consoles to use it in reaserch, please donate to:

PayPal: mh.nasr@outlook.com