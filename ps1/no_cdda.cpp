// The two members of psyqo's cdrom-device-cdda.cpp that its cdrom-device.cpp calls. Defined here, the linker leaves that
// object out of the archive, and its CD audio player with it: 1,084 bytes (a static action with a vtable, so
// --gc-sections keeps it). This game plays no CD audio: its music is XA (xa_music.cpp). FBZ2 needs the room at 2 MB
// (mania-release-fbz2-fit, ledger MA-232). Calling playCDDA*, pauseCDDA or getPlaybackLocation brings the object back and
// stops the link with a duplicate definition: delete this file then.
#include "psyqo/cdrom-device.hh"
#include "psyqo/hardware/cdrom.hh"
#include "psyqo/kernel.hh"

// Called only while a getPlaybackLocation is pending, and nothing here can start one.
void psyqo::CDRomDevice::ActionBase::queueGetLocationCallback(bool) { Kernel::abort("no CD audio"); }

// As psyqo's.
void psyqo::CDRomDevice::setVolume(uint8_t leftToLeft, uint8_t rightToLeft, uint8_t leftToRight, uint8_t rightToRight) {
    MaskedIRQ masked;
    Hardware::CDRom::LeftToLeftVolume = leftToLeft;
    Hardware::CDRom::RightToLeftVolume = rightToLeft;
    Hardware::CDRom::LeftToRightVolume = leftToRight;
    Hardware::CDRom::RightToRightVolume = rightToRight;
    Hardware::CDRom::VolumeSettings = 0x20;
}
