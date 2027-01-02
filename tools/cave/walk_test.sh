#!/usr/bin/env bash
# Can you walk out of everywhere? (walk_test.c, on the cave last made.)  wsl -d Ubuntu-24.04 -- bash tools/cave/walk_test.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
gcc -O2 -Wall -Wextra -Isrc/cave -Isaturn/cave/gen tools/cave/walk_test.c src/cave/cave.c saturn/cave/gen/cave_data.c -o /tmp/walk_test
/tmp/walk_test saturn/cave
gcc -O2 -Wall -Wextra -Isrc/cave -Isaturn/cave/gen tools/cave/clear_test.c src/cave/cave.c saturn/cave/gen/cave_data.c -lm -o /tmp/clear_test
/tmp/clear_test saturn/cave
