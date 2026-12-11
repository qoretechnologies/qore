%modern

# runs DelPrivate, whose del takes a call reference to a private static method of its class (qore#9237)

%requires DelPrivate

map printf("%s\n", $1), DelPrivate::Setup::getLog();
printf("end\n");
