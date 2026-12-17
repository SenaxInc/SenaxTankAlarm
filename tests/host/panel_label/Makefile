# Host test for the solar panel's label on the server's client config page (CONFIG_GENERATOR_HTML):
# the block of its figures, shown for the RS485 voltage monitor, filled by loadConfig() and
# written as "solarPanel" by collectConfig().
#
#   make test
#
# Needs node (18 or later). ARDUINOJSON_DIR, which CI passes to every suite, is not used.

NODE ?= node

.PHONY: test

test:
	$(NODE) panel_label_test.js
