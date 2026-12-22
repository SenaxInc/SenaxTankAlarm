# Host tests for the solar panel badge on the server's site page (panelBadge() in
# SITE_CONFIG_HTML), which is made of what panelday::writeStatus() writes for each client, and for
# the solar charger's badge beside it (chargerBadge()), made of what charger::writePage() writes.
#
#   make test
#
# Needs node (18 or later). ARDUINOJSON_DIR, which CI passes to every suite, is not used.

NODE ?= node

.PHONY: test

test:
	$(NODE) panel_badge_test.js
	$(NODE) charger_badge_test.js
