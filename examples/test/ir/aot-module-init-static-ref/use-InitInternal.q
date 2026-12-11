%modern

# runs InitInternal, whose init takes a call reference to a private:internal static method of its class (qore#9237)

%requires InitInternal

map printf("%s\n", $1), InitInternal::Setup::getLog();
printf("end\n");
