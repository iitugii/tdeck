#pragma once
#include <time.h>

void ClockServiceInit();
void ClockServiceUpdate();
void ClockServiceSetGpsTime(struct tm utc);
bool ClockServiceIsApproximate();
