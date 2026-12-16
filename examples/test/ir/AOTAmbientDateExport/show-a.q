#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern
%requires AmbientDateExportA

# the uses of AmbientDateExportA's date literals in a program (qore#9119)
AmbientDateExportA::C c();
printf("D: %y\nL: %y\nE: %y\nget_default: %y\ngetD: %y\ngetE: %y\ngetS: %y\n", AmbientDateExportA::D,
    AmbientDateExportA::L[0], AmbientDateExportA::E, AmbientDateExportA::get_default(), c.getD(), c.getE(),
    AmbientDateExportA::C::getS());
