set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_CROSSCOMPILING 1)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)

set(NOWARN "-Wno-format -Wno-builtin-declaration-mismatch -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-char-subscripts" CACHE STRING "" FORCE)

set(FLAGS "-mcpu=cortex-m33 -mthumb -mfloat-abi=softfp -mfpu=fpv5-sp-d16 --specs=nano.specs --specs=nosys.specs -O2 -g -ffunction-sections -fdata-sections -Wno-error=implicit-function-declaration -DCLOCK_MONOTONIC=1 ${NOWARN}" CACHE STRING "" FORCE)

set(CMAKE_C_FLAGS_INIT   "-std=c11 ${FLAGS} -D'__attribute__(x)='" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_INIT "-std=c++11 ${FLAGS} -fno-rtti -D'__attribute__(x)='" CACHE STRING "" FORCE)

set(__BIG_ENDIAN__ 0)
