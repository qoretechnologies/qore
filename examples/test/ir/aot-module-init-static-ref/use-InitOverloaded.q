%modern

# runs InitOverloaded, whose init is a call reference to an overloaded static method (qore#9237)

%requires InitOverloaded

map printf("%s\n", $1), InitOverloaded::Setup::getLog();
printf("end\n");
