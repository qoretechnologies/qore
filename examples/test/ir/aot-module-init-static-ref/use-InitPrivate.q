%modern

# runs InitPrivate, whose init takes a call reference to a private static method of its class (qore#9237)

%requires InitPrivate

map printf("%s\n", $1), InitPrivate::Setup::getLog();
printf("end\n");
