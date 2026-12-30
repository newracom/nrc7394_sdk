"""Optional dependencies: pyserial (live serial sources), spidev (only probed, never required)."""
try:
    import serial
    import serial.tools.list_ports
except ImportError:  # pyserial missing: --sim / --replay still work
    serial = None
