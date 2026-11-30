# Panda Run and Debug in CLion

## Initial setup: reset cache and reload project

First open the **CMake** tool window, right-click the active profile, and select
**Reset Cache and Reload Project**. Wait for CMake configuration to finish
before choosing a Run or Debug configuration. Repeat this after changing cached
tool paths.

![CMake menu with Reset Cache and Reload Project selected](docs/images/clion/reset-cache-and-reload.png)

In **Settings > Build, Execution, Deployment > CMake**, enable **MinGW-Debug**,
choose build type **Debug** and toolchain **MinGW**, then apply the settings.
The project selects the ARM compiler through `cmake/ArmToolchain.cmake`.

![CLion CMake settings showing MinGW-Debug and the MinGW toolchain](docs/images/clion/cmake-profile.png)

## Run and Debug configurations

Use these two configurations with OpenOCD:

| Configuration | Button | Result |
| --- | --- | --- |
| **Panda Run (HEX)** | **Run** | Build, flash and verify HEX, then reset/run the board |
| **Panda Debug (ELF)** | **Debug** | Build, upload ELF and debug through OpenOCD and ARM GDB |

Choose your enabled **MinGW-Debug** CMake profile, which uses
`cmake-build-mingw-debug/`. Its name is an IDE label; the project uses the ARM
compiler configured in `cmake/ArmToolchain.cmake`.

## Panda Run (HEX)

Choose **MinGW-Debug** in the toolbar's CMake profiles. The attached screenshot
also shows **Panda OpenOCD** selected under debug profiles; that selection is
used for debugging.

![Toolbar profile chooser showing MinGW-Debug and Panda OpenOCD](docs/images/clion/profile-selection.png)

Open **Run > Edit Configurations > Panda Run (HEX)**. This screenshot shows
your existing configuration, with `stm32f103-rtos-template` as the target and the HEX in
the Executable field:

![Panda Run HEX configuration with the firmware target and HEX executable](docs/images/clion/panda-run-hex.png)

In **Run > Edit Configurations > Panda Run (HEX)**, configure the entry to
launch CMake's `flash` target:

| Field | Value |
| --- | --- |
| Target | `stm32f103-rtos-template` |
| Executable | `$CMakeCurrentExecutableName$` (the CMake executable) |
| Program arguments | `--build "$CMakeCurrentBuildDir$" --target flash` |
| Working directory | `$PROJECT_DIR$` |
| Before launch | **Build** enabled |

Click **Run**. The `flash` target invokes OpenOCD with the generated HEX,
verifies the upload, resets the MCU and exits. A debugger profile is not needed
for this action.

If the Executable field currently points to `stm32f103-rtos-template.hex`, replace it with
CMake as shown above. The HEX is the firmware input used by the `flash` target.

## Panda Debug (ELF)

The screenshot shows **Panda Debug (ELF)** selected with the **MinGW-Debug**
CMake profile and **Panda OpenOCD** debug profile in the toolbar.

![Panda Debug ELF configuration with the firmware target, ELF executable and Panda OpenOCD profile selected](docs/images/clion/panda-debug-elf.png)

In **Run > Edit Configurations > Panda Debug (ELF)**, use:

| Field | Value |
| --- | --- |
| Target | `stm32f103-rtos-template` |
| Executable | `stm32f103-rtos-template` (resolves to the ELF) |
| Working directory | `$PROJECT_DIR$` |
| Before launch | **Build** enabled |

Select the **Panda OpenOCD** debug profile in the toolbar, set a breakpoint in
`main.c` and click **Debug**. Resume execution after a breakpoint to run the
application.

### Panda OpenOCD debug profile

Under **Settings > Build, Execution, Deployment > Debugger > Debug Profiles**,
add or select a **GDB Server** profile named **Panda OpenOCD**:

| Setting | Value |
| --- | --- |
| GDB server executable | `C:/Tools/xpack-openocd-0.12.0-7/bin/openocd.exe` |
| Server arguments | `-f debug/panda-stlink.cfg` |
| Server working directory | This project's root, containing `CMakeLists.txt` and `debug/` |
| Use external GDB server | Unchecked |
| Upload executable | **Always** |
| Reset command | `monitor reset halt`, before and after upload |
| Debugger executable | `C:/Tools/arm-gnu-toolchain-15.3.rel2/bin/arm-none-eabi-gdb.exe` |
| Connection | `localhost:3333` |
| Persistent session | Unchecked |

Adjust the executable paths to your installation. The server working directory
must point to this `stm32f1-rtos-template` checkout. OpenOCD starts from this
profile; the separate CMake `debug-server` target is for terminal use.

See [CLion debug profiles](https://www.jetbrains.com/help/clion/debug-profiles.html)
and [debug servers](https://www.jetbrains.com/help/clion/debug-servers.html) for
the IDE settings.

## View USART characters in CLion

Connect the Panda's **USB Type-B** port to the computer with a data cable,
power the board and enable the **TX/RX DIP switches**. USART1 uses **PA9 (TX)**
and **PA10 (RX)** through the board's CH340 USB-to-serial connection.

### Open Serial Connections

Choose **View > Tool Windows > Serial Connections**. If the window is missing,
install or enable the **Serial Port Monitor** plugin in **Settings > Plugins**.

![CLion View menu showing Tool Windows and Serial Connections](docs/images/clion/serial-connections-open.png)

### Select the port and connect

In **Ports & Profiles**, select the board's **USB2.0-Serial / CH340** COM port.
The screenshot uses **COM6**; your computer may assign a different number.
Check **Windows Device Manager > Ports (COM & LPT)** if needed.

Use these settings to match the USART driver:

| Setting | Value |
| --- | --- |
| Baud | **9600** |
| Bits | **8** |
| Stop bits | **1** |
| Parity | **None** |
| New line | **CR/LF** |
| Encoding | **US-ASCII** |
| Local echo | Off |
| Hardware flow control | None |

Click **Connect**, then run or resume the firmware. Characters sent by
`Usart1_TransmitByte()` or `Usart1_TransmitString()` appear in the serial window.

![CLion Serial Connections with the USB serial port, 9600 baud and Connect button](docs/images/clion/serial-connections-connect.png)

The current `main.c` calls `Usart1_Init()`, but the task transmit calls are
commented out. Enable the desired transmit calls, rebuild and flash to see
their output. Use `\r\n` at the end of strings to display separate lines.
If the port is busy, disconnect other serial terminals using it.

## Keep configuration changes after a CMake reload

`cmake/Clion.cmake` generates `.run/Panda_Run_HEX.run.xml` and
`.run/Panda_Debug_ELF.run.xml` from the templates in `cmake/clion/`.

For persistent Panda Run settings, update these attributes in
[cmake/clion/Panda_Run_HEX.run.xml.in](cmake/clion/Panda_Run_HEX.run.xml.in)
to match the configuration above:

```xml
RUN_PATH="$CMakeCurrentExecutableName$"
PROGRAM_PARAMS="--build &quot;$CMakeCurrentBuildDir$&quot; --target flash"
```

Keep `TARGET_NAME="@EXECUTABLE@"` and the existing **Build** step. CMake reloads
can overwrite direct edits to generated `.run/` files. The OpenOCD debug profile
is configured separately in CLion.

## Equivalent terminal commands

Run these PowerShell commands from the project root. CMake and Ninja must be
on PATH; toolchain and OpenOCD paths come from the CMake files described in
[README.md](README.md#required-tools).

### Configure and build

```powershell
cmake --preset debug
cmake --build cmake-build-debug
```

The `debug` preset uses `cmake-build-debug/`. For an existing CLion build, use
`cmake-build-mingw-debug/` in the commands below instead.

### Flash and run HEX

```powershell
cmake --build cmake-build-debug --target flash
```

This builds the firmware and executes the equivalent OpenOCD programming command:

```powershell
& 'C:/Tools/xpack-openocd-0.12.0-7/bin/openocd.exe' -f debug/panda-stlink.cfg -c 'program {cmake-build-debug/stm32f103-rtos-template.hex} verify reset exit'
```

### Debug ELF

In **terminal 1**, build/upload the ELF and keep OpenOCD running:

```powershell
cmake --build cmake-build-debug --target debug-server
```

In **terminal 2**, connect ARM GDB using the same build's ELF:

```powershell
& 'C:/Tools/arm-gnu-toolchain-15.3.rel2/bin/arm-none-eabi-gdb.exe' cmake-build-debug/stm32f103-rtos-template.elf -x debug/panda-attach.gdb
```

The script connects to `localhost:3333`, resets/halts the MCU and sets a
breakpoint at `main`. In GDB, use:

```text
continue
next
print SystemCoreClock
continue
```

Use `next` and `print` while stopped at a breakpoint. To finish, interrupt GDB
with **Ctrl+C**, enter `quit`, then stop OpenOCD in terminal 1 with **Ctrl+C**.

## Quick checks

- Stop the existing debug session and its server in **Services** before
  flashing or starting another server that uses ST-Link.
- If `flash` is missing, check `OPENOCD_BIN_DIR` and reload CMake.
- If OpenOCD cannot find `debug/panda-stlink.cfg`, check its working directory.
- Use `arm-none-eabi-gdb.exe` in the debug profile for ARM source debugging.
- Output files are `stm32f103-rtos-template.elf`, `.hex`, `.bin` and `.map` in the active
  build directory. ELF carries the debug information; HEX is used for flashing.
