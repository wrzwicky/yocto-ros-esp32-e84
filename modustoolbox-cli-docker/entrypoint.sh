#!/bin/sh
if [ -z "$CY_TOOLS_PATHS" ]; then
  d=$(ls -d /opt/*/ModusToolbox/tools_* /opt/ModusToolbox/tools_* \
        "$HOME"/ModusToolbox/tools_* 2>/dev/null | sort -V | tail -1)
  [ -n "$d" ] && export CY_TOOLS_PATHS="$d"
fi
exec "$@"
