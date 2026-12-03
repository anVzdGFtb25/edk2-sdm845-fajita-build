/** @file
  Empty library instance for the Qualcomm display-stack compile probe.

  Deliberately provides no symbols: the point of the probe is to have the
  linker report every Qualcomm API the display stack needs but the EDK2
  tree does not provide yet.
**/

#include <Uefi.h>

VOID
QcomPortProbeStub (
  VOID
  )
{
}
