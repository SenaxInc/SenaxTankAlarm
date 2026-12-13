# Checks of lift_from_sketch.py, the script that copies functions, #defines and variables out of a
# sketch for the suites that build code that is in no header (see ../README.md):
#
#   make -C tests/host/tools test
#
# lift_from_sketch_test.py runs the script on small sketches written for each case, and compares
# what it writes, or how it stops, with what it should. It needs python3 alone.

# Paths are resolved from this Makefile's location, so the checks run from any directory.
SUITE_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

PYTHON ?= python3

.PHONY: test
test:
	$(PYTHON) $(SUITE_DIR)/lift_from_sketch_test.py
