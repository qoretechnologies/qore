%modern

class IntMethod {
    string label(int value) { return "int"; }
}

class AbstractMethods {
    abstract string label(bool value);
    abstract string label(int value);
}

class BoolMethod inherits AbstractMethods {
    string label(bool value) { return "bool"; }
}

class Combined inherits IntMethod, BoolMethod {
    public {
        const Name = (new Combined()).className();
    }
}

%ifdef CASE_VALUE
const CaseName = Combined::Name + "!";
sub show(string value) {
    switch (value) {
%ifdef NESTED_AMBIENT_CASE
        # a case before it whose code has a switch with a case value that is arithmetic on a date literal without a
        # zone (which qcc evaluates when the case is matched): the value with the class constant is still computed
        # when the parse is committed (qore#8045)
        case "x": {
            switch (now()) {
                case > 2024-01-01T00:00:00 + 1D: printf("later\n"); break;
            }
            break;
        }
%endif
        case CaseName: printf("matched\n"); break;
    }
}
show("Combined!");
%else
printf("%s\n", Combined::Name);
%endif
