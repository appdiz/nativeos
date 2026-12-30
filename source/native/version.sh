#!/bin/bash
# The console's Cargo package version 0.major.minor is the single release source.
set -eu
v=$(sed -n 's/^version = "0\.\([0-9][0-9]*\.[0-9][0-9]*\)"[[:space:]]*$/\1/p' services/console/Cargo.toml)
[[ $v =~ ^[0-9]+\.[0-9]+$ ]]
printf '#define NATIVE_VERSION "%s"\n#define NATIVE_VERSION_W L"%s"\n' "$v" "$v" > "$1/version.h"
