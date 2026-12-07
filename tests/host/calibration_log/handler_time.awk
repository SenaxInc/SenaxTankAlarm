# Prints the lines of handleCalibrationPost() that take a calibration entry's time, from
#   double timestamp = doc["timestamp"].as<double>();
# to the end of the time check: the line "  }" that closes the block holding the handler's
# "Invalid timestamp" refusal. The Makefile writes them to build/handler_time.inc, and the test
# builds them with stand-ins for what they call, so that it checks the handler's own lines.
# Fails when they are not found whole.
#
#   awk -f handler_time.awk TankAlarm-112025-Server-BluesOpta.ino > handler_time.inc

{ sub(/\r$/, "") }

/^static void handleCalibrationPost\(EthernetClient &client, const String &body\) \{$/ {
  inHandler = 1
  next
}

inHandler && /^}$/ { exit }

inHandler && /^  double timestamp = doc\["timestamp"\]\.as<double>\(\);$/ { taking = 1 }

taking {
  print
  if ($0 ~ /respondStatus\(client, 400, F\("Invalid timestamp/) {
    refusal = 1
  }
  if (refusal && $0 ~ /^  }$/) {
    found = 1
    exit
  }
}

END {
  if (!found) {
    print "handler_time.awk: the time lines of handleCalibrationPost() were not found" > "/dev/stderr"
    exit 1
  }
}
