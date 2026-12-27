#!/bin/bash
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"

source /opt/ros/humble/setup.bash
source /home/bill/microros_ws/install/local_setup.bash   # micro_ros_setup, already built
unset RMW_IMPLEMENTATION

cd "$HERE"    # firmware/ is created in the current directory
[ -d firmware ] || ros2 run micro_ros_setup create_firmware_ws.sh generate_lib

GCC_BIN="$HOME/mtb-gcc/opt/Tools/mtb-gcc-arm-eabi/14.2.1/gcc/bin"
export PATH="$GCC_BIN:$PATH"
export TOOLCHAIN_PREFIX="$GCC_BIN/arm-none-eabi-"

ros2 run micro_ros_setup build_firmware.sh "$HERE/toolchain.cmake" "$HERE/colcon.meta"
