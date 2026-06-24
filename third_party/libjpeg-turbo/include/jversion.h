/* jversion.h — vendored version header for libjpeg-turbo 3.0.3
 * (Step 8 / Task 3).
 *
 * In an upstream build this file is produced by CMake's configure_file()
 * from jversion.h.in. We vendor a static copy so jerror.c (the only
 * vendored .c file that includes jversion.h) compiles cleanly.
 */

#ifndef JVERSION_INCLUDED
#define JVERSION_INCLUDED

#if JPEG_LIB_VERSION >= 80
#define JVERSION  "8d  15-Jan-2012"
#elif JPEG_LIB_VERSION >= 70
#define JVERSION  "7  27-Jun-2009"
#else
#define JVERSION  "6b  27-Mar-1998"
#endif

#define JCOPYRIGHT1 \
  "Copyright (C) 2009-2024 D. R. Commander\n" \
  "Copyright (C) 2015, 2020 Google, Inc.\n" \
  "Copyright (C) 2019-2020 Arm Limited\n" \
  "Copyright (C) 2015-2016, 2018 Matthieu Darbois\n" \
  "Copyright (C) 2011-2016 Siarhei Siamashka\n" \
  "Copyright (C) 2015 Intel Corporation\n"
#define JCOPYRIGHT2 \
  "Copyright (C) 2013-2014 Linaro Limited\n" \
  "Copyright (C) 2013-2014 MIPS Technologies, Inc.\n" \
  "Copyright (C) 2009, 2012 Pierre Ossman for Cendio AB\n" \
  "Copyright (C) 2009-2011 Nokia Corporation and/or its subsidiary(-ies)\n" \
  "Copyright (C) 1999-2006 MIYASAKA Masaru\n" \
  "Copyright (C) 1999 Ken Murchison\n" \
  "Copyright (C) 1991-2020 Thomas G. Lane, Guido Vollbeding\n"

#define JCOPYRIGHT_SHORT \
  "Copyright (C) 1991-2024 The libjpeg-turbo Project and many others"

#endif /* JVERSION_INCLUDED */