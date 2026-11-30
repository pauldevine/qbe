/* Redirect to the real single-precision soft-float libm surface.
 * This stubinc dir is -I'd before minic/include, so without this shim the
 * (formerly empty) math.h here would SHADOW the real one and the MicroPython
 * float build would have no isnan/floorf/powf/... declarations.  The real
 * header's macros are inert under MICROPY_FLOAT_IMPL_NONE (nothing references
 * them) and softfloat.c is dead-stripped by --gc-sections in that case. */
#include "../../../minic/include/math.h"
