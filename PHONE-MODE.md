# Butter Bot Phone Mode

Keith's add-on to the stock CircuitMess Butter Bot firmware: see what Butter Bot sees and drive
him from a phone's web browser over the trailer Wi-Fi. No app to install.

## Use it
- **Turn on / off:** hold the power button 1 to 2.5 seconds and let go.
  (A quick tap still starts listening; holding 3+ seconds still turns him off.)
- He joins the saved Wi-Fi and **says his address** (like "1 9 2 dot 1 6 8 dot 1 dot 2 3").
  Type that into Chrome on a phone that's on the same Wi-Fi.
- **First time / new trailer:** he can't find saved Wi-Fi, so he opens a hotspot called
  **ButterBot-Setup**. Join it on the phone, open **192.168.4.1**, type the trailer Wi-Fi name and
  password, tap Save. Switch the phone back to the trailer Wi-Fi.

## On the page
- Live camera (320x240, the stock remote only gets 128x128)
- Joystick: drag to drive, let go to stop. If the phone stops talking to him for 0.4 s, he stops.
- Photo: takes a sharper 640x480 still you can save to the phone (video pauses for a second)
- Joke, Fact, Pass Butter, Dance, Beep, STOP
- "Make him say..." box: type anything and he says it
- Wi-Fi button to change networks, Exit to leave Phone Mode

## Safety
- Won't drive forward toward a table edge (bottom sensor) or into something in front (front sensor),
  following the sensor settings from the stock remote. Turning in place and backing up still work.
- Won't drive while charging.

## What changed vs stock
- `main/src/States/PhoneState.*` – the new mode
- `main/src/PhoneMode/*` – Wi-Fi join/setup hotspot, web server, web pages
- `main/main.cpp` – power-button hold to toggle Phone Mode
- `sdkconfig` – `CONFIG_LWIP_MAX_SOCKETS` 2 -> 10 so the web server has sockets
- `.github/workflows/build.yml` – builds the firmware on GitHub

## Undo
CircuitBlocks (code.circuitmess.com) -> log in -> **Restore Firmware** puts the stock firmware back.
