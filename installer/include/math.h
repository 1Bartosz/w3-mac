// The C library for the recompiled code on a Mac without Apple's SDK: only what it uses (tools/installer.py).
#pragma once
#define W3_MATH(x) double x(double); float x##f(float);
W3_MATH(sqrt) W3_MATH(rint) W3_MATH(nearbyint) W3_MATH(trunc) W3_MATH(floor) W3_MATH(ceil) W3_MATH(round) W3_MATH(fabs)
long lrint(double); long lrintf(float); double fmod(double, double); double copysign(double, double); float copysignf(float, float);
