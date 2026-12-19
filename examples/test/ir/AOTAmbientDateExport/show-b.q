#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern
%requires AmbientDateExportB

# the uses of AmbientDateExportA's date literals in a module compiled against it (qore#9119)
print(AmbientDateExportB::show());
