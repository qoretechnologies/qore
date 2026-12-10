#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# helper of TabularProfilerEncoding.qtest: prints the file that this process loads the DataProvider module from, which
# the profiler helpers must load it from too

%modern

%requires DataProvider

printf("file: %s\n", get_module_hash().DataProvider.filename);
