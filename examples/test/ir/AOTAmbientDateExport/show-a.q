#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern
%requires AmbientDateExportA

# the uses of AmbientDateExportA's date literals in a program (qore#9119)
AmbientDateExportA::C c();
printf("D: %y\nL: %y\nE: %y\nG: %y\nget_default: %y\ngetD: %y\ngetE: %y\ngetS: %y\n"
    + "getGap: %y\ngetGapNy: %y\ngetFold: %y\ngetGapOffset: %y\ngetTime: %y\n"
    + "getTimeOffset: %y\n",
    AmbientDateExportA::D, AmbientDateExportA::L[0], AmbientDateExportA::E,
    AmbientDateExportA::G, AmbientDateExportA::get_default(), c.getD(), c.getE(), AmbientDateExportA::C::getS(),
    c.getGap(), c.getGapNy(), c.getFold(), c.getGapOffset(), c.getTime(), c.getTimeOffset());
