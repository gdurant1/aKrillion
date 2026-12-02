#!/usr/bin/env bash
set -e

sudo apt-get update
sudo apt-get install -y build-essential cmake git libssl-dev libcurl4-openssl-dev rapidjson-dev

if [ ! -d "$HOME/bridges-cxx" ]; then
    git clone --depth 1 https://github.com/BridgesUNCC/bridges-cxx "$HOME/bridges-cxx" || true
fi
if [ -d "$HOME/bridges-cxx/src" ]; then
    ln -sfn src "$HOME/bridges-cxx/include"
fi

cd "$(dirname "$0")/../backend"
cmake -S . -B build
cmake --build build