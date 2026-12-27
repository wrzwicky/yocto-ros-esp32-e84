# mtb_shared

This folder holds the ModusToolbox shared libraries used by the firmware (core-make, FreeRTOS,
wifi-host-driver, ml-middleware, image-jpeg-codec and others). They are not stored in git:
everything here except this README is ignored.

## How to generate it

From the repository root:

    cd e84_robot
    make getlibs

`getlibs` reads the dependency manifests in each project's `deps/` folder (`proj_cm33_s`,
`proj_cm33_ns`, `proj_cm55`) and downloads the library versions they pin (`deps/assetlocks.json`)
into this folder. It needs network access.

Do not edit files in here; changes are lost the next time the libraries are fetched. Make changes
in the project sources or in the BSP instead. The BSP (`e84_robot/bsps/TARGET_APP_KIT_PSE84_AI`)
is committed to git and is not touched by `getlibs`.
