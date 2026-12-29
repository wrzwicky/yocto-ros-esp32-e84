#!/bin/bash
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"

# Outline:
# 1. Install ROS2 Humble for your system
# 2. Install MicroROS builder into ROS2
# 3. Use builder to generate library code
# 4. Build library

# NOTE I keep having random errors. Run these commands by hand if script fails.

###

# 1. Install ROS2 Humble for your system
# -- up to you

# 2. Install MicroROS builder into ROS2
source /opt/ros/$ROS_DISTRO/setup.bash
#- rosdep update --rosdistro=$ROS_DISTRO || exit 1  #github throttles this, which breaks it
mkdir -p uros_builder && cd uros_builder
[ -d src/micro_ros_setup ] || git clone -b $ROS_DISTRO https://github.com/micro-ROS/micro_ros_setup.git src/micro_ros_setup
rosdep install --from-paths src --ignore-src -y
colcon build
source install/local_setup.bash

# 3. Use builder to generate library code
unset RMW_IMPLEMENTATION

# 3. Use builder to generate library code
cd "$HERE"    # firmware/ is created in the current directory
[ -d firmware ] || ros2 run micro_ros_setup create_firmware_ws.sh generate_lib

# 4. Build library
GCC_BIN="/opt/Tools/mtb-gcc-arm-eabi/14.2.1/gcc/bin"
export PATH="$GCC_BIN:$PATH"
export TOOLCHAIN_PREFIX="$GCC_BIN/arm-none-eabi-"
ros2 run micro_ros_setup build_firmware.sh "$HERE/toolchain.cmake" "$HERE/colcon.meta"
