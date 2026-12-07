# Prints the lines of handleCalibrationPost() that take a calibration entry's time, from
#   double timestamp = doc["timestamp"].as<double>();
# to the end of the time check after it: the second line that is only "  }". The Makefile writes
# them to build/handler_time.inc, and the test builds them with stand-ins for what they call, so
# that it checks the handler's own lines. Fails when they are not found whole.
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
  if ($0 ~ /^  }$/ && ++closed == 2) {
    exit
  }
}

END {
  if (closed != 2) {
    print "handler_time.awk: the time lines of handleCalibrationPost() were not found" > "/dev/stderr"
    exit 1
  }
}
