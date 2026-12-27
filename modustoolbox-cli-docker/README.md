# modustoolbox-cli-docker
My Docker container builder for Infineon's ModusToolbox suite.

AI:R - written by human with advice from Claude.

Infineon hosts a ton of tools to help build software for their microcontrollers. They offer a single GUI installer for normal use cases, but I wanted just the CLI tools, and I wanted it wrapped up in a container for management. This project builds said container.

Modus packages must be downloaded by you, and placed in a `downloads` folder. This project will build the container, add dependencies, and install all the downloaded packages.

This project has limited value due to:
 - Infineon has a [main GUI installer](https://softwaretools.infineon.com/tools/com.ifx.tb.tool.modustoolboxsetup) that downloads and installs all packages for you. Downloading those packages individually is more work than necessary, though it makes it possible to archive a known config for future reference.
 - I wanted this kit to be CLI-only, but some of the apps in the toolkit require a GUI. Since X-Windows needs to be activated for those tools, the above GUI installer becomes reasonable.
 - I created a new WSL image to do all my development, so it would have been totally reasonable to install the tools directly into that image.
 -  You can search GitHub for "modustoolbox docker" for alternatives to this builder.

Infineon has a "[home repo](https://github.com/Infineon/modustoolbox-software)" where they keep links to the main Modus resources.

## Preparing packages to install

Note that Infineon has a "Local Content Storage utility" that can download packages for offline installation, but to get the utility, you need to first install the whole ModusToolbox. The only alternative is to download the packages you need by hand.

For the list of packages you need, see [Installing ModusToolbox™ software without the Setup program](https://community.infineon.com/t5/Knowledge-Base-Articles/Installing-ModusToolbox-software-without-the-Setup-program/ta-p/945668). Download the *.deb files, and put them in the `downloads` dir.

This is the exact set I used to work with the E84 processor. Builder just adds everything in downloads to the container, so you should be able to pick any version, or add tools.

 - ModusToolboxProgtools_2.0.0.2521.deb
 - modustoolbox_3.9.0.18765_Linux_x64.deb
 - mtbgccpackage_14.2.1.265_Linux_x64.deb
 - modustoolboxpackmachinelearning_3.3.0.2864_Linux_x64.deb
 - modustoolboxpackmultisense_1.7.0.887_Linux_x64.deb
 - modustoolboxedgeprotectsecuritysuite_2.4.0.977_Linux_x64.deb

## Building the container

 - Install Docker into your system. If using Microsoft WSL, install Docker directly into that container, do not use Docker Desktop for Windows (which creates its own private WSL image.)
 - Run `./buildit` to make the container.

## Running in WSL

 - Just run `./runit` to enter the container's shell with all features active. You can run all the tools directly from here.
 - Once you know what you need, copy runit, add `bash -c "commands"` to script the operation.
 - This container is relatively minimal; do your editing in main distro, and only enter container for the tools.

