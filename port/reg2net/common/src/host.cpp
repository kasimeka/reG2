// reG2's platform functions the engine declares itself (snapshot.cpp, scoreboard.cpp, shot_visuals.cpp: compat's
// clock, video and input), as the host's services (host.hpp).
#include "reg2client/host.hpp"

unsigned port_FrameCount()
{
    return reg2client::TheHost().clock.FrameCount();
}
unsigned long long port_NowNs()
{
    return reg2client::TheHost().clock.NowNs();
}
double port_ClockSpeed()
{
    return reg2client::TheHost().clock.Speed();
}
bool port_PadMode()
{
    return reg2client::TheHost().input.PadMode();
}
bool port_TouchMode()
{
    return reg2client::TheHost().input.TouchMode != nullptr && reg2client::TheHost().input.TouchMode();
}
bool port_ScoresHeld()
{
    return reg2client::TheHost().input.ScoresHeld();
}
unsigned short port_TypedChar(int dik)
{
    return reg2client::TheHost().input.TypedChar(dik);
}
