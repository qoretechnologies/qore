# Copyright (C) 2026 Qore Technologies, s.r.o.
# a method name inherited from a private base class and from a public one: every call of it from outside the class,
# also by name and through a call reference, calls the public base's method, in every execution mode and with qcc
# (qore#6611, qore#6612); a static method of a privately inherited class is refused by name (qore#6608)
%modern
class A { static string s() { return "A"; } string m() { return "Am"; } }
class P { static string s() { return "P"; } string m() { return "Pm"; } }
class B inherits private A, P {}
sub t(string label, code c) { try { printf("%s: %y\n", label, c()); } catch (hash<ExceptionInfo> ex) { printf("%s: %s\n", label, ex.err); } }
t("direct static", auto sub () { return B::s(); });
t("direct method", auto sub () { return (new B()).m(); });
t("call_static_method", auto sub () { return call_static_method("B", "s"); });
t("call_object_method", auto sub () { return call_object_method(new B(), "m"); });
t("static ref", auto sub () { code c = \B::s(); return c(); });
t("method ref", auto sub () { B b(); code c = \b.m(); return c(); });
class Q { static string s() { return "Qs"; } }
class R inherits private Q {}
t("private only by name", auto sub () { return call_static_method("R", "s"); });
