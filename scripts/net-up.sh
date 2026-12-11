#!/bin/bash
# Recreate the virbr0 bridge for the QNX VM after a WSL restart
if ! ip link show virbr0 >/dev/null 2>&1; then
  sudo ip link add virbr0 type bridge
  sudo ip addr add 192.168.122.1/24 dev virbr0
fi
sudo ip link set virbr0 up
