#pragma once
#include "cpu.h"

// photo_look.c: on is 1 while the free camera drives the view, eye its position (world, metres); 0 ends the look.
void photo_look_frame(Cpu *c, int on, const double eye[3]);
