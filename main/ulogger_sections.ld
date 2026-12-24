/*
 * Keeps the copy of the debug module table that uLogger Cloud reads from the
 * ELF file. An INFO section stays in the ELF but is not loaded onto the device.
 */
SECTIONS
{
  .ulogger.debug_modules 0 (INFO) :
  {
    KEEP(*(.ulogger.debug_modules))
  }
}
