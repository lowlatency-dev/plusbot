#!/bin/bash
set -e
cd /opt/plusbot
export LD_LIBRARY_PATH=/opt/build/td/build:$LD_LIBRARY_PATH
exec /opt/plusbot/build/plusbot
