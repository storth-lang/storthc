#!/bin/sh

set -xe

../../build/storthc build -t wasm --noentry demo.st -o demo.wasm
