INCOMPLETE! The project is well ahead of this repo, but needs organization before being checked in. I'm treating this as a progressive backup for now.

AI:W - Project is AI written and human reviews. I'm using this project to learn AI trends and capabilities, so much of it is AI-written, though I'm not using an agent so it passes through my hands before going into the code.

This is a mono-repo. The sub-dirs are seperate projects that are built individually. The main projects are the yocto, esp32, and e84 dirs, while the other dirs contain support and libraries.

Also, I am using a custom virtual machine (using Microsoft WSL) to house all this so the tools don't pollute my main system. OS 

`microros_lib`
  ROS support for chips too small for ROS proper. Needs a MicroROS Agent running on another computer to pass messages between microros and ROS protocols.
`mtb_shared`
  Shared components for the Modus ToolBox (Infineon chip) builds.
`~/.modustoolbox`
  More shared components for Modus ToolBox, manged by `make getlibs`.

`e84_robot`
  Code for the Infineon E84 chip. Receives images from the ESP32, runs them through a Yolo model on the internal NPU.
`modustoolbox-cli-docker`
  Docker script to wrap all Modus Toolbox pieces into a container. I'm abandoning this since all development is inside a dedicated VM, thus I can install the tools directly. Originally developed out of paranoia, and Infineon's installer being a little weird and alot broken.

