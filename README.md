# yocto-ros-esp32-e84
My learning project for building a little Robot OS cluster using Yocto and the ESP32-S3 and Infineon E84 chips.

## Status
**INCOMPLETE!** The project is well ahead of this repo, but needs organization before being checked in. I'm treating this as a progressive backup for now.

**AI:W** - Project is AI written and human reviews. I'm using this project to learn AI trends and capabilities, so much of it is AI-written, though I'm not using an agent so it passes through my hands before going into the code.

**This is a mono-repo.** The sub-dirs are seperate projects that are built individually. The main projects are the yocto, esp32, and e84 dirs, while the other dirs contain support and libraries.

## Installation

I use a custom virtual machine (using Microsoft WSL) to house all this so the tools don't pollute my main system. This all runs nicely under **Ubuntu 22.04**. A Docker sub-project is included that can further sequester the Infineon tools.

Further instructions are contained in each core project.

## Sub-Projects

* `microros_lib` = ROS support
  * Library for chips too small for ROS proper. Needs a MicroROS Agent running on another computer to pass messages between microros and ROS protocols.
* `mtb_shared` = Infineon support
  * Shared components for the Modus ToolBox (Infineon chip) builds.
* `~/.modustoolbox` = Infineon support
  * More shared components for Modus ToolBox, manged by `make getlibs`.
* `modustoolbox-cli-docker` = Infineon support
  * My Docker container builder for Infineon's ModusToolbox suite.
  * Works well, though configuration gets a little fiddly.
  * I'm abandoning this since all development is inside a dedicated VM, thus I can install the tools directly. Originally developed out of paranoia, and Infineon's installer being a little weird and alot broken.

* `e84_robot` = core Infineon project
  * Main code for the Infineon E84 chip. Receives images from the ESP32, then runs them through a Yolo model on the internal NPU.
* `esp32_robot` = core ESP32 project
* Yocto/ROS core project

* microROS agent
* ROS2 proper
  * ros2 run rqt_image_view rqt_image_view

## Misc

My device's serial port is at:
```text
/dev/serial/by-id/usb-Cypress_Semiconductor_KitProg3_CMSIS-DAP_13150D98012D2400-if02
```
and usually also at `/dev/ttyACM0`.

Known installed paths:

```text
CY_TOOLS_PATHS=/opt/Tools/ModusToolbox/tools_3.9
GCC=/opt/Tools/mtb-gcc-arm-eabi/14.2.1/gcc/bin
```

`project-creator-cli` is not on `PATH`; invoke it as:

```bash
"$CY_TOOLS_PATHS/project-creator/project-creator-cli" --help
```
