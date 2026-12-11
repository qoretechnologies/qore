%modern

# runs DelInternal, whose del takes a call reference to a private:internal static method of its class (qore#9237)

%requires DelInternal

map printf("%s\n", $1), DelInternal::Setup::getLog();
printf("end\n");
