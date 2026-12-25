%modern
%disable-all-warnings

class Item {
    public { int a = 5; }
    auto get(auto v) { return v; }
}
string sub text(auto v) { return v.typeCode() == NT_OBJECT ? v.className() : sprintf("%y", v); }
int sub size_of(string s) { return s.size(); }

auto sub f0(hash<auto> x) { return (map 7, x).a; }
auto sub f1(hash<auto> x) { return (map 7, x).a.b; }
auto sub f2(hash<auto> x) { return (map 7, x){"a"}; }
auto sub f3(hash<auto> x) { return (map 7, x)[0]; }
auto sub f4(hash<auto> x) { return (map 7, x) + 1; }
auto sub f5(hash<auto> x) { return (map 7, x) + "z"; }
auto sub f6(hash<auto> x) { return (map 7, x).size(); }
auto sub f7(hash<auto> x) { return (map 7, x) ? "yes" : "no"; }
auto sub f8(hash<auto> x) { return text(map 7, x); }
auto sub f9(hash<auto> x) { return (1, (map 7, x)); }
auto sub f10(hash<auto> x) { return (map 7, x, True).a; }
auto sub f11(hash<auto> x) { return (map 7, x, True){"a"}; }
auto sub f12(hash<auto> x) { return (map 7, x, True) + 1; }
auto sub f13(hash<auto> x) { return (1, (map 7, x, True)); }
auto sub f14(hash<auto> x) { return (map 1.5, x).a; }
auto sub f15(hash<auto> x) { return (map 1.5, x).a.b; }
auto sub f16(hash<auto> x) { return (map 1.5, x){"a"}; }
auto sub f17(hash<auto> x) { return (map 1.5, x)[0]; }
auto sub f18(hash<auto> x) { return (map 1.5, x) + 1; }
auto sub f19(hash<auto> x) { return (map 1.5, x) + "z"; }
auto sub f20(hash<auto> x) { return (map 1.5, x).size(); }
auto sub f21(hash<auto> x) { return (map 1.5, x) ? "yes" : "no"; }
auto sub f22(hash<auto> x) { return text(map 1.5, x); }
auto sub f23(hash<auto> x) { return (1, (map 1.5, x)); }
auto sub f24(hash<auto> x) { return (map 1.5, x, True).a; }
auto sub f25(hash<auto> x) { return (map 1.5, x, True){"a"}; }
auto sub f26(hash<auto> x) { return (map 1.5, x, True) + 1; }
auto sub f27(hash<auto> x) { return (1, (map 1.5, x, True)); }
auto sub f28(hash<auto> x) { return (map True, x).a; }
auto sub f29(hash<auto> x) { return (map True, x).a.b; }
auto sub f30(hash<auto> x) { return (map True, x){"a"}; }
auto sub f31(hash<auto> x) { return (map True, x)[0]; }
auto sub f32(hash<auto> x) { return (map True, x) + 1; }
auto sub f33(hash<auto> x) { return (map True, x) + "z"; }
auto sub f34(hash<auto> x) { return (map True, x).size(); }
auto sub f35(hash<auto> x) { return (map True, x) ? "yes" : "no"; }
auto sub f36(hash<auto> x) { return text(map True, x); }
auto sub f37(hash<auto> x) { return (1, (map True, x)); }
auto sub f38(hash<auto> x) { return (map True, x, True).a; }
auto sub f39(hash<auto> x) { return (map True, x, True){"a"}; }
auto sub f40(hash<auto> x) { return (map True, x, True) + 1; }
auto sub f41(hash<auto> x) { return (1, (map True, x, True)); }
auto sub f42(hash<auto> x) { return (map "text", x).a; }
auto sub f43(hash<auto> x) { return (map "text", x).a.b; }
auto sub f44(hash<auto> x) { return (map "text", x){"a"}; }
auto sub f45(hash<auto> x) { return (map "text", x)[0]; }
auto sub f46(hash<auto> x) { return (map "text", x) + 1; }
auto sub f47(hash<auto> x) { return (map "text", x) + "z"; }
auto sub f48(hash<auto> x) { return (map "text", x).size(); }
auto sub f49(hash<auto> x) { return (map "text", x) ? "yes" : "no"; }
auto sub f50(hash<auto> x) { return text(map "text", x); }
auto sub f51(hash<auto> x) { return (1, (map "text", x)); }
auto sub f52(hash<auto> x) { return (map "text", x, True).a; }
auto sub f53(hash<auto> x) { return (map "text", x, True){"a"}; }
auto sub f54(hash<auto> x) { return (map "text", x, True) + 1; }
auto sub f55(hash<auto> x) { return (1, (map "text", x, True)); }
auto sub f56(hash<auto> x) { return (map 2024-01-02Z, x).a; }
auto sub f57(hash<auto> x) { return (map 2024-01-02Z, x).a.b; }
auto sub f58(hash<auto> x) { return (map 2024-01-02Z, x){"a"}; }
auto sub f59(hash<auto> x) { return (map 2024-01-02Z, x)[0]; }
auto sub f60(hash<auto> x) { return (map 2024-01-02Z, x) + 1; }
auto sub f61(hash<auto> x) { return (map 2024-01-02Z, x) + "z"; }
auto sub f62(hash<auto> x) { return (map 2024-01-02Z, x).size(); }
auto sub f63(hash<auto> x) { return (map 2024-01-02Z, x) ? "yes" : "no"; }
auto sub f64(hash<auto> x) { return text(map 2024-01-02Z, x); }
auto sub f65(hash<auto> x) { return (1, (map 2024-01-02Z, x)); }
auto sub f66(hash<auto> x) { return (map 2024-01-02Z, x, True).a; }
auto sub f67(hash<auto> x) { return (map 2024-01-02Z, x, True){"a"}; }
auto sub f68(hash<auto> x) { return (map 2024-01-02Z, x, True) + 1; }
auto sub f69(hash<auto> x) { return (1, (map 2024-01-02Z, x, True)); }
auto sub f70(hash<auto> x) { return (map binary("bin"), x).a; }
auto sub f71(hash<auto> x) { return (map binary("bin"), x).a.b; }
auto sub f72(hash<auto> x) { return (map binary("bin"), x){"a"}; }
auto sub f73(hash<auto> x) { return (map binary("bin"), x)[0]; }
auto sub f74(hash<auto> x) { return (map binary("bin"), x) + 1; }
auto sub f75(hash<auto> x) { return (map binary("bin"), x) + "z"; }
auto sub f76(hash<auto> x) { return (map binary("bin"), x).size(); }
auto sub f77(hash<auto> x) { return (map binary("bin"), x) ? "yes" : "no"; }
auto sub f78(hash<auto> x) { return text(map binary("bin"), x); }
auto sub f79(hash<auto> x) { return (1, (map binary("bin"), x)); }
auto sub f80(hash<auto> x) { return (map binary("bin"), x, True).a; }
auto sub f81(hash<auto> x) { return (map binary("bin"), x, True){"a"}; }
auto sub f82(hash<auto> x) { return (map binary("bin"), x, True) + 1; }
auto sub f83(hash<auto> x) { return (1, (map binary("bin"), x, True)); }
auto sub f84(hash<auto> x) { return (map (4, 2), x).a; }
auto sub f85(hash<auto> x) { return (map (4, 2), x).a.b; }
auto sub f86(hash<auto> x) { return (map (4, 2), x){"a"}; }
auto sub f87(hash<auto> x) { return (map (4, 2), x)[0]; }
auto sub f88(hash<auto> x) { return (map (4, 2), x) + 1; }
auto sub f89(hash<auto> x) { return (map (4, 2), x) + "z"; }
auto sub f90(hash<auto> x) { return (map (4, 2), x).size(); }
auto sub f91(hash<auto> x) { return (map (4, 2), x) ? "yes" : "no"; }
auto sub f92(hash<auto> x) { return text(map (4, 2), x); }
auto sub f93(hash<auto> x) { return (1, (map (4, 2), x)); }
auto sub f94(hash<auto> x) { return (map (4, 2), x, True).a; }
auto sub f95(hash<auto> x) { return (map (4, 2), x, True){"a"}; }
auto sub f96(hash<auto> x) { return (map (4, 2), x, True) + 1; }
auto sub f97(hash<auto> x) { return (1, (map (4, 2), x, True)); }
auto sub f98(hash<auto> x) { return (map {"b": 3} + {}, x).a; }
auto sub f99(hash<auto> x) { return (map {"b": 3} + {}, x).a.b; }
auto sub f100(hash<auto> x) { return (map {"b": 3} + {}, x){"a"}; }
auto sub f101(hash<auto> x) { return (map {"b": 3} + {}, x)[0]; }
auto sub f102(hash<auto> x) { return (map {"b": 3} + {}, x) + 1; }
auto sub f103(hash<auto> x) { return (map {"b": 3} + {}, x) + "z"; }
auto sub f104(hash<auto> x) { return (map {"b": 3} + {}, x).size(); }
auto sub f105(hash<auto> x) { return (map {"b": 3} + {}, x) ? "yes" : "no"; }
auto sub f106(hash<auto> x) { return text(map {"b": 3} + {}, x); }
auto sub f107(hash<auto> x) { return (1, (map {"b": 3} + {}, x)); }
auto sub f108(hash<auto> x) { return (map {"b": 3} + {}, x, True).a; }
auto sub f109(hash<auto> x) { return (map {"b": 3} + {}, x, True){"a"}; }
auto sub f110(hash<auto> x) { return (map {"b": 3} + {}, x, True) + 1; }
auto sub f111(hash<auto> x) { return (1, (map {"b": 3} + {}, x, True)); }
auto sub f112(hash<auto> x) { return (map new Item(), x).a; }
auto sub f113(hash<auto> x) { return (map new Item(), x).a.b; }
auto sub f114(hash<auto> x) { return (map new Item(), x){"a"}; }
auto sub f115(hash<auto> x) { return (map new Item(), x)[0]; }
auto sub f116(hash<auto> x) { return (map new Item(), x) + 1; }
auto sub f117(hash<auto> x) { return (map new Item(), x) + "z"; }
auto sub f118(hash<auto> x) { return (map new Item(), x).size(); }
auto sub f119(hash<auto> x) { return (map new Item(), x) ? "yes" : "no"; }
auto sub f120(hash<auto> x) { return text(map new Item(), x); }
auto sub f121(hash<auto> x) { return (1, (map new Item(), x)); }
auto sub f122(hash<auto> x) { return (map new Item(), x, True).a; }
auto sub f123(hash<auto> x) { return (map new Item(), x, True){"a"}; }
auto sub f124(hash<auto> x) { return (map new Item(), x, True) + 1; }
auto sub f125(hash<auto> x) { return (1, (map new Item(), x, True)); }
auto sub f126(hash<auto> x) { return (map $1.value, x).a; }
auto sub f127(hash<auto> x) { return (map $1.value, x).a.b; }
auto sub f128(hash<auto> x) { return (map $1.value, x){"a"}; }
auto sub f129(hash<auto> x) { return (map $1.value, x)[0]; }
auto sub f130(hash<auto> x) { return (map $1.value, x) + 1; }
auto sub f131(hash<auto> x) { return (map $1.value, x) + "z"; }
auto sub f132(hash<auto> x) { return (map $1.value, x).size(); }
auto sub f133(hash<auto> x) { return (map $1.value, x) ? "yes" : "no"; }
auto sub f134(hash<auto> x) { return text(map $1.value, x); }
auto sub f135(hash<auto> x) { return (1, (map $1.value, x)); }
auto sub f136(hash<auto> x) { return (map $1.value, x, True).a; }
auto sub f137(hash<auto> x) { return (map $1.value, x, True){"a"}; }
auto sub f138(hash<auto> x) { return (map $1.value, x, True) + 1; }
auto sub f139(hash<auto> x) { return (1, (map $1.value, x, True)); }
auto sub f140(string x) { return (map 7, x).a; }
auto sub f141(string x) { return (map 7, x){"a"}; }
auto sub f142(string x) { return (map 7, x) + 1; }
auto sub f143(string x) { return (1, (map 7, x)); }
auto sub f144(string x) { return (map 7, x, True).a; }
auto sub f145(string x) { return (map 7, x, True){"a"}; }
auto sub f146(string x) { return (map 7, x, True) + 1; }
auto sub f147(string x) { return (1, (map 7, x, True)); }
auto sub f148(string x) { return (map 1.5, x).a; }
auto sub f149(string x) { return (map 1.5, x){"a"}; }
auto sub f150(string x) { return (map 1.5, x) + 1; }
auto sub f151(string x) { return (1, (map 1.5, x)); }
auto sub f152(string x) { return (map 1.5, x, True).a; }
auto sub f153(string x) { return (map 1.5, x, True){"a"}; }
auto sub f154(string x) { return (map 1.5, x, True) + 1; }
auto sub f155(string x) { return (1, (map 1.5, x, True)); }
auto sub f156(string x) { return (map True, x).a; }
auto sub f157(string x) { return (map True, x){"a"}; }
auto sub f158(string x) { return (map True, x) + 1; }
auto sub f159(string x) { return (1, (map True, x)); }
auto sub f160(string x) { return (map True, x, True).a; }
auto sub f161(string x) { return (map True, x, True){"a"}; }
auto sub f162(string x) { return (map True, x, True) + 1; }
auto sub f163(string x) { return (1, (map True, x, True)); }
auto sub f164(string x) { return (map "text", x).a; }
auto sub f165(string x) { return (map "text", x){"a"}; }
auto sub f166(string x) { return (map "text", x) + 1; }
auto sub f167(string x) { return (1, (map "text", x)); }
auto sub f168(string x) { return (map "text", x, True).a; }
auto sub f169(string x) { return (map "text", x, True){"a"}; }
auto sub f170(string x) { return (map "text", x, True) + 1; }
auto sub f171(string x) { return (1, (map "text", x, True)); }
auto sub f172(string x) { return (map 2024-01-02Z, x).a; }
auto sub f173(string x) { return (map 2024-01-02Z, x){"a"}; }
auto sub f174(string x) { return (map 2024-01-02Z, x) + 1; }
auto sub f175(string x) { return (1, (map 2024-01-02Z, x)); }
auto sub f176(string x) { return (map 2024-01-02Z, x, True).a; }
auto sub f177(string x) { return (map 2024-01-02Z, x, True){"a"}; }
auto sub f178(string x) { return (map 2024-01-02Z, x, True) + 1; }
auto sub f179(string x) { return (1, (map 2024-01-02Z, x, True)); }
auto sub f180(string x) { return (map binary("bin"), x).a; }
auto sub f181(string x) { return (map binary("bin"), x){"a"}; }
auto sub f182(string x) { return (map binary("bin"), x) + 1; }
auto sub f183(string x) { return (1, (map binary("bin"), x)); }
auto sub f184(string x) { return (map binary("bin"), x, True).a; }
auto sub f185(string x) { return (map binary("bin"), x, True){"a"}; }
auto sub f186(string x) { return (map binary("bin"), x, True) + 1; }
auto sub f187(string x) { return (1, (map binary("bin"), x, True)); }
auto sub f188(string x) { return (map (4, 2), x).a; }
auto sub f189(string x) { return (map (4, 2), x){"a"}; }
auto sub f190(string x) { return (map (4, 2), x) + 1; }
auto sub f191(string x) { return (1, (map (4, 2), x)); }
auto sub f192(string x) { return (map (4, 2), x, True).a; }
auto sub f193(string x) { return (map (4, 2), x, True){"a"}; }
auto sub f194(string x) { return (map (4, 2), x, True) + 1; }
auto sub f195(string x) { return (1, (map (4, 2), x, True)); }
auto sub f196(string x) { return (map {"b": 3} + {}, x).a; }
auto sub f197(string x) { return (map {"b": 3} + {}, x){"a"}; }
auto sub f198(string x) { return (map {"b": 3} + {}, x) + 1; }
auto sub f199(string x) { return (1, (map {"b": 3} + {}, x)); }
auto sub f200(string x) { return (map {"b": 3} + {}, x, True).a; }
auto sub f201(string x) { return (map {"b": 3} + {}, x, True){"a"}; }
auto sub f202(string x) { return (map {"b": 3} + {}, x, True) + 1; }
auto sub f203(string x) { return (1, (map {"b": 3} + {}, x, True)); }
auto sub f204(string x) { return (map new Item(), x).a; }
auto sub f205(string x) { return (map new Item(), x){"a"}; }
auto sub f206(string x) { return (map new Item(), x) + 1; }
auto sub f207(string x) { return (1, (map new Item(), x)); }
auto sub f208(string x) { return (map new Item(), x, True).a; }
auto sub f209(string x) { return (map new Item(), x, True){"a"}; }
auto sub f210(string x) { return (map new Item(), x, True) + 1; }
auto sub f211(string x) { return (1, (map new Item(), x, True)); }
auto sub f212(int x) { return (map 7, x).a; }
auto sub f213(int x) { return (map 7, x){"a"}; }
auto sub f214(int x) { return (map 7, x) + 1; }
auto sub f215(int x) { return (1, (map 7, x)); }
auto sub f216(int x) { return (map 7, x, True).a; }
auto sub f217(int x) { return (map 7, x, True){"a"}; }
auto sub f218(int x) { return (map 7, x, True) + 1; }
auto sub f219(int x) { return (1, (map 7, x, True)); }
auto sub f220(int x) { return (map 1.5, x).a; }
auto sub f221(int x) { return (map 1.5, x){"a"}; }
auto sub f222(int x) { return (map 1.5, x) + 1; }
auto sub f223(int x) { return (1, (map 1.5, x)); }
auto sub f224(int x) { return (map 1.5, x, True).a; }
auto sub f225(int x) { return (map 1.5, x, True){"a"}; }
auto sub f226(int x) { return (map 1.5, x, True) + 1; }
auto sub f227(int x) { return (1, (map 1.5, x, True)); }
auto sub f228(int x) { return (map True, x).a; }
auto sub f229(int x) { return (map True, x){"a"}; }
auto sub f230(int x) { return (map True, x) + 1; }
auto sub f231(int x) { return (1, (map True, x)); }
auto sub f232(int x) { return (map True, x, True).a; }
auto sub f233(int x) { return (map True, x, True){"a"}; }
auto sub f234(int x) { return (map True, x, True) + 1; }
auto sub f235(int x) { return (1, (map True, x, True)); }
auto sub f236(int x) { return (map "text", x).a; }
auto sub f237(int x) { return (map "text", x){"a"}; }
auto sub f238(int x) { return (map "text", x) + 1; }
auto sub f239(int x) { return (1, (map "text", x)); }
auto sub f240(int x) { return (map "text", x, True).a; }
auto sub f241(int x) { return (map "text", x, True){"a"}; }
auto sub f242(int x) { return (map "text", x, True) + 1; }
auto sub f243(int x) { return (1, (map "text", x, True)); }
auto sub f244(int x) { return (map 2024-01-02Z, x).a; }
auto sub f245(int x) { return (map 2024-01-02Z, x){"a"}; }
auto sub f246(int x) { return (map 2024-01-02Z, x) + 1; }
auto sub f247(int x) { return (1, (map 2024-01-02Z, x)); }
auto sub f248(int x) { return (map 2024-01-02Z, x, True).a; }
auto sub f249(int x) { return (map 2024-01-02Z, x, True){"a"}; }
auto sub f250(int x) { return (map 2024-01-02Z, x, True) + 1; }
auto sub f251(int x) { return (1, (map 2024-01-02Z, x, True)); }
auto sub f252(int x) { return (map binary("bin"), x).a; }
auto sub f253(int x) { return (map binary("bin"), x){"a"}; }
auto sub f254(int x) { return (map binary("bin"), x) + 1; }
auto sub f255(int x) { return (1, (map binary("bin"), x)); }
auto sub f256(int x) { return (map binary("bin"), x, True).a; }
auto sub f257(int x) { return (map binary("bin"), x, True){"a"}; }
auto sub f258(int x) { return (map binary("bin"), x, True) + 1; }
auto sub f259(int x) { return (1, (map binary("bin"), x, True)); }
auto sub f260(int x) { return (map (4, 2), x).a; }
auto sub f261(int x) { return (map (4, 2), x){"a"}; }
auto sub f262(int x) { return (map (4, 2), x) + 1; }
auto sub f263(int x) { return (1, (map (4, 2), x)); }
auto sub f264(int x) { return (map (4, 2), x, True).a; }
auto sub f265(int x) { return (map (4, 2), x, True){"a"}; }
auto sub f266(int x) { return (map (4, 2), x, True) + 1; }
auto sub f267(int x) { return (1, (map (4, 2), x, True)); }
auto sub f268(int x) { return (map {"b": 3} + {}, x).a; }
auto sub f269(int x) { return (map {"b": 3} + {}, x){"a"}; }
auto sub f270(int x) { return (map {"b": 3} + {}, x) + 1; }
auto sub f271(int x) { return (1, (map {"b": 3} + {}, x)); }
auto sub f272(int x) { return (map {"b": 3} + {}, x, True).a; }
auto sub f273(int x) { return (map {"b": 3} + {}, x, True){"a"}; }
auto sub f274(int x) { return (map {"b": 3} + {}, x, True) + 1; }
auto sub f275(int x) { return (1, (map {"b": 3} + {}, x, True)); }
auto sub f276(int x) { return (map new Item(), x).a; }
auto sub f277(int x) { return (map new Item(), x){"a"}; }
auto sub f278(int x) { return (map new Item(), x) + 1; }
auto sub f279(int x) { return (1, (map new Item(), x)); }
auto sub f280(int x) { return (map new Item(), x, True).a; }
auto sub f281(int x) { return (map new Item(), x, True){"a"}; }
auto sub f282(int x) { return (map new Item(), x, True) + 1; }
auto sub f283(int x) { return (1, (map new Item(), x, True)); }
auto sub f284(date x) { return (map 7, x).a; }
auto sub f285(date x) { return (map 7, x){"a"}; }
auto sub f286(date x) { return (map 7, x) + 1; }
auto sub f287(date x) { return (1, (map 7, x)); }
auto sub f288(date x) { return (map 7, x, True).a; }
auto sub f289(date x) { return (map 7, x, True){"a"}; }
auto sub f290(date x) { return (map 7, x, True) + 1; }
auto sub f291(date x) { return (1, (map 7, x, True)); }
auto sub f292(date x) { return (map 1.5, x).a; }
auto sub f293(date x) { return (map 1.5, x){"a"}; }
auto sub f294(date x) { return (map 1.5, x) + 1; }
auto sub f295(date x) { return (1, (map 1.5, x)); }
auto sub f296(date x) { return (map 1.5, x, True).a; }
auto sub f297(date x) { return (map 1.5, x, True){"a"}; }
auto sub f298(date x) { return (map 1.5, x, True) + 1; }
auto sub f299(date x) { return (1, (map 1.5, x, True)); }
auto sub f300(date x) { return (map True, x).a; }
auto sub f301(date x) { return (map True, x){"a"}; }
auto sub f302(date x) { return (map True, x) + 1; }
auto sub f303(date x) { return (1, (map True, x)); }
auto sub f304(date x) { return (map True, x, True).a; }
auto sub f305(date x) { return (map True, x, True){"a"}; }
auto sub f306(date x) { return (map True, x, True) + 1; }
auto sub f307(date x) { return (1, (map True, x, True)); }
auto sub f308(date x) { return (map "text", x).a; }
auto sub f309(date x) { return (map "text", x){"a"}; }
auto sub f310(date x) { return (map "text", x) + 1; }
auto sub f311(date x) { return (1, (map "text", x)); }
auto sub f312(date x) { return (map "text", x, True).a; }
auto sub f313(date x) { return (map "text", x, True){"a"}; }
auto sub f314(date x) { return (map "text", x, True) + 1; }
auto sub f315(date x) { return (1, (map "text", x, True)); }
auto sub f316(date x) { return (map 2024-01-02Z, x).a; }
auto sub f317(date x) { return (map 2024-01-02Z, x){"a"}; }
auto sub f318(date x) { return (map 2024-01-02Z, x) + 1; }
auto sub f319(date x) { return (1, (map 2024-01-02Z, x)); }
auto sub f320(date x) { return (map 2024-01-02Z, x, True).a; }
auto sub f321(date x) { return (map 2024-01-02Z, x, True){"a"}; }
auto sub f322(date x) { return (map 2024-01-02Z, x, True) + 1; }
auto sub f323(date x) { return (1, (map 2024-01-02Z, x, True)); }
auto sub f324(date x) { return (map binary("bin"), x).a; }
auto sub f325(date x) { return (map binary("bin"), x){"a"}; }
auto sub f326(date x) { return (map binary("bin"), x) + 1; }
auto sub f327(date x) { return (1, (map binary("bin"), x)); }
auto sub f328(date x) { return (map binary("bin"), x, True).a; }
auto sub f329(date x) { return (map binary("bin"), x, True){"a"}; }
auto sub f330(date x) { return (map binary("bin"), x, True) + 1; }
auto sub f331(date x) { return (1, (map binary("bin"), x, True)); }
auto sub f332(date x) { return (map (4, 2), x).a; }
auto sub f333(date x) { return (map (4, 2), x){"a"}; }
auto sub f334(date x) { return (map (4, 2), x) + 1; }
auto sub f335(date x) { return (1, (map (4, 2), x)); }
auto sub f336(date x) { return (map (4, 2), x, True).a; }
auto sub f337(date x) { return (map (4, 2), x, True){"a"}; }
auto sub f338(date x) { return (map (4, 2), x, True) + 1; }
auto sub f339(date x) { return (1, (map (4, 2), x, True)); }
auto sub f340(date x) { return (map {"b": 3} + {}, x).a; }
auto sub f341(date x) { return (map {"b": 3} + {}, x){"a"}; }
auto sub f342(date x) { return (map {"b": 3} + {}, x) + 1; }
auto sub f343(date x) { return (1, (map {"b": 3} + {}, x)); }
auto sub f344(date x) { return (map {"b": 3} + {}, x, True).a; }
auto sub f345(date x) { return (map {"b": 3} + {}, x, True){"a"}; }
auto sub f346(date x) { return (map {"b": 3} + {}, x, True) + 1; }
auto sub f347(date x) { return (1, (map {"b": 3} + {}, x, True)); }
auto sub f348(date x) { return (map new Item(), x).a; }
auto sub f349(date x) { return (map new Item(), x){"a"}; }
auto sub f350(date x) { return (map new Item(), x) + 1; }
auto sub f351(date x) { return (1, (map new Item(), x)); }
auto sub f352(date x) { return (map new Item(), x, True).a; }
auto sub f353(date x) { return (map new Item(), x, True){"a"}; }
auto sub f354(date x) { return (map new Item(), x, True) + 1; }
auto sub f355(date x) { return (1, (map new Item(), x, True)); }
auto sub f356(Item x) { return (map 7, x).a; }
auto sub f357(Item x) { return (map 7, x){"a"}; }
auto sub f358(Item x) { return (map 7, x) + 1; }
auto sub f359(Item x) { return (1, (map 7, x)); }
auto sub f360(Item x) { return (map 7, x, True).a; }
auto sub f361(Item x) { return (map 7, x, True){"a"}; }
auto sub f362(Item x) { return (map 7, x, True) + 1; }
auto sub f363(Item x) { return (1, (map 7, x, True)); }
auto sub f364(Item x) { return (map 1.5, x).a; }
auto sub f365(Item x) { return (map 1.5, x){"a"}; }
auto sub f366(Item x) { return (map 1.5, x) + 1; }
auto sub f367(Item x) { return (1, (map 1.5, x)); }
auto sub f368(Item x) { return (map 1.5, x, True).a; }
auto sub f369(Item x) { return (map 1.5, x, True){"a"}; }
auto sub f370(Item x) { return (map 1.5, x, True) + 1; }
auto sub f371(Item x) { return (1, (map 1.5, x, True)); }
auto sub f372(Item x) { return (map True, x).a; }
auto sub f373(Item x) { return (map True, x){"a"}; }
auto sub f374(Item x) { return (map True, x) + 1; }
auto sub f375(Item x) { return (1, (map True, x)); }
auto sub f376(Item x) { return (map True, x, True).a; }
auto sub f377(Item x) { return (map True, x, True){"a"}; }
auto sub f378(Item x) { return (map True, x, True) + 1; }
auto sub f379(Item x) { return (1, (map True, x, True)); }
auto sub f380(Item x) { return (map "text", x).a; }
auto sub f381(Item x) { return (map "text", x){"a"}; }
auto sub f382(Item x) { return (map "text", x) + 1; }
auto sub f383(Item x) { return (1, (map "text", x)); }
auto sub f384(Item x) { return (map "text", x, True).a; }
auto sub f385(Item x) { return (map "text", x, True){"a"}; }
auto sub f386(Item x) { return (map "text", x, True) + 1; }
auto sub f387(Item x) { return (1, (map "text", x, True)); }
auto sub f388(Item x) { return (map 2024-01-02Z, x).a; }
auto sub f389(Item x) { return (map 2024-01-02Z, x){"a"}; }
auto sub f390(Item x) { return (map 2024-01-02Z, x) + 1; }
auto sub f391(Item x) { return (1, (map 2024-01-02Z, x)); }
auto sub f392(Item x) { return (map 2024-01-02Z, x, True).a; }
auto sub f393(Item x) { return (map 2024-01-02Z, x, True){"a"}; }
auto sub f394(Item x) { return (map 2024-01-02Z, x, True) + 1; }
auto sub f395(Item x) { return (1, (map 2024-01-02Z, x, True)); }
auto sub f396(Item x) { return (map binary("bin"), x).a; }
auto sub f397(Item x) { return (map binary("bin"), x){"a"}; }
auto sub f398(Item x) { return (map binary("bin"), x) + 1; }
auto sub f399(Item x) { return (1, (map binary("bin"), x)); }
auto sub f400(Item x) { return (map binary("bin"), x, True).a; }
auto sub f401(Item x) { return (map binary("bin"), x, True){"a"}; }
auto sub f402(Item x) { return (map binary("bin"), x, True) + 1; }
auto sub f403(Item x) { return (1, (map binary("bin"), x, True)); }
auto sub f404(Item x) { return (map (4, 2), x).a; }
auto sub f405(Item x) { return (map (4, 2), x){"a"}; }
auto sub f406(Item x) { return (map (4, 2), x) + 1; }
auto sub f407(Item x) { return (1, (map (4, 2), x)); }
auto sub f408(Item x) { return (map (4, 2), x, True).a; }
auto sub f409(Item x) { return (map (4, 2), x, True){"a"}; }
auto sub f410(Item x) { return (map (4, 2), x, True) + 1; }
auto sub f411(Item x) { return (1, (map (4, 2), x, True)); }
auto sub f412(Item x) { return (map {"b": 3} + {}, x).a; }
auto sub f413(Item x) { return (map {"b": 3} + {}, x){"a"}; }
auto sub f414(Item x) { return (map {"b": 3} + {}, x) + 1; }
auto sub f415(Item x) { return (1, (map {"b": 3} + {}, x)); }
auto sub f416(Item x) { return (map {"b": 3} + {}, x, True).a; }
auto sub f417(Item x) { return (map {"b": 3} + {}, x, True){"a"}; }
auto sub f418(Item x) { return (map {"b": 3} + {}, x, True) + 1; }
auto sub f419(Item x) { return (1, (map {"b": 3} + {}, x, True)); }
auto sub f420(Item x) { return (map new Item(), x).a; }
auto sub f421(Item x) { return (map new Item(), x){"a"}; }
auto sub f422(Item x) { return (map new Item(), x) + 1; }
auto sub f423(Item x) { return (1, (map new Item(), x)); }
auto sub f424(Item x) { return (map new Item(), x, True).a; }
auto sub f425(Item x) { return (map new Item(), x, True){"a"}; }
auto sub f426(Item x) { return (map new Item(), x, True) + 1; }
auto sub f427(Item x) { return (1, (map new Item(), x, True)); }
auto sub f428(hash<auto> x) { int i = map 7, x; return i + 1; }
auto sub f429(int x) { string s = map "text", x; return s.size(); }
auto sub f430(hash<auto> x) { return size_of(map "text", x); }
auto sub f431(hash<auto> x) { return (map 7, x, False).a; }
auto sub f432(int x) { return map $1 + 1, (map (4, 2), x); }
auto sub f433(hash<auto> x) { return map $1, (map 7, x); }
auto sub f434(hash<auto> x) { return (map {"a": $1}, (map 7, x)).a; }
auto sub f435(hash<auto> x) { reference<hash<auto>> r = \x; return (map 7, r).a; }
auto sub f436(hash<auto> x) { Item i(); return i.get((map 7, x).a); }

hash<string, code> all = {
    "hash: map int, member": string sub () { return text(f0({"a": 1, "value": new Item()})); },
    "hash: map int, member of a member": string sub () { return text(f1({"a": 1, "value": new Item()})); },
    "hash: map int, key": string sub () { return text(f2({"a": 1, "value": new Item()})); },
    "hash: map int, index": string sub () { return text(f3({"a": 1, "value": new Item()})); },
    "hash: map int, sum": string sub () { return text(f4({"a": 1, "value": new Item()})); },
    "hash: map int, append": string sub () { return text(f5({"a": 1, "value": new Item()})); },
    "hash: map int, size": string sub () { return text(f6({"a": 1, "value": new Item()})); },
    "hash: map int, condition": string sub () { return text(f7({"a": 1, "value": new Item()})); },
    "hash: map int, argument": string sub () { return text(f8({"a": 1, "value": new Item()})); },
    "hash: map int, list": string sub () { return text(f9({"a": 1, "value": new Item()})); },
    "hash: map if int, member": string sub () { return text(f10({"a": 1, "value": new Item()})); },
    "hash: map if int, key": string sub () { return text(f11({"a": 1, "value": new Item()})); },
    "hash: map if int, sum": string sub () { return text(f12({"a": 1, "value": new Item()})); },
    "hash: map if int, list": string sub () { return text(f13({"a": 1, "value": new Item()})); },
    "hash: map float, member": string sub () { return text(f14({"a": 1, "value": new Item()})); },
    "hash: map float, member of a member": string sub () { return text(f15({"a": 1, "value": new Item()})); },
    "hash: map float, key": string sub () { return text(f16({"a": 1, "value": new Item()})); },
    "hash: map float, index": string sub () { return text(f17({"a": 1, "value": new Item()})); },
    "hash: map float, sum": string sub () { return text(f18({"a": 1, "value": new Item()})); },
    "hash: map float, append": string sub () { return text(f19({"a": 1, "value": new Item()})); },
    "hash: map float, size": string sub () { return text(f20({"a": 1, "value": new Item()})); },
    "hash: map float, condition": string sub () { return text(f21({"a": 1, "value": new Item()})); },
    "hash: map float, argument": string sub () { return text(f22({"a": 1, "value": new Item()})); },
    "hash: map float, list": string sub () { return text(f23({"a": 1, "value": new Item()})); },
    "hash: map if float, member": string sub () { return text(f24({"a": 1, "value": new Item()})); },
    "hash: map if float, key": string sub () { return text(f25({"a": 1, "value": new Item()})); },
    "hash: map if float, sum": string sub () { return text(f26({"a": 1, "value": new Item()})); },
    "hash: map if float, list": string sub () { return text(f27({"a": 1, "value": new Item()})); },
    "hash: map bool, member": string sub () { return text(f28({"a": 1, "value": new Item()})); },
    "hash: map bool, member of a member": string sub () { return text(f29({"a": 1, "value": new Item()})); },
    "hash: map bool, key": string sub () { return text(f30({"a": 1, "value": new Item()})); },
    "hash: map bool, index": string sub () { return text(f31({"a": 1, "value": new Item()})); },
    "hash: map bool, sum": string sub () { return text(f32({"a": 1, "value": new Item()})); },
    "hash: map bool, append": string sub () { return text(f33({"a": 1, "value": new Item()})); },
    "hash: map bool, size": string sub () { return text(f34({"a": 1, "value": new Item()})); },
    "hash: map bool, condition": string sub () { return text(f35({"a": 1, "value": new Item()})); },
    "hash: map bool, argument": string sub () { return text(f36({"a": 1, "value": new Item()})); },
    "hash: map bool, list": string sub () { return text(f37({"a": 1, "value": new Item()})); },
    "hash: map if bool, member": string sub () { return text(f38({"a": 1, "value": new Item()})); },
    "hash: map if bool, key": string sub () { return text(f39({"a": 1, "value": new Item()})); },
    "hash: map if bool, sum": string sub () { return text(f40({"a": 1, "value": new Item()})); },
    "hash: map if bool, list": string sub () { return text(f41({"a": 1, "value": new Item()})); },
    "hash: map string, member": string sub () { return text(f42({"a": 1, "value": new Item()})); },
    "hash: map string, member of a member": string sub () { return text(f43({"a": 1, "value": new Item()})); },
    "hash: map string, key": string sub () { return text(f44({"a": 1, "value": new Item()})); },
    "hash: map string, index": string sub () { return text(f45({"a": 1, "value": new Item()})); },
    "hash: map string, sum": string sub () { return text(f46({"a": 1, "value": new Item()})); },
    "hash: map string, append": string sub () { return text(f47({"a": 1, "value": new Item()})); },
    "hash: map string, size": string sub () { return text(f48({"a": 1, "value": new Item()})); },
    "hash: map string, condition": string sub () { return text(f49({"a": 1, "value": new Item()})); },
    "hash: map string, argument": string sub () { return text(f50({"a": 1, "value": new Item()})); },
    "hash: map string, list": string sub () { return text(f51({"a": 1, "value": new Item()})); },
    "hash: map if string, member": string sub () { return text(f52({"a": 1, "value": new Item()})); },
    "hash: map if string, key": string sub () { return text(f53({"a": 1, "value": new Item()})); },
    "hash: map if string, sum": string sub () { return text(f54({"a": 1, "value": new Item()})); },
    "hash: map if string, list": string sub () { return text(f55({"a": 1, "value": new Item()})); },
    "hash: map date, member": string sub () { return text(f56({"a": 1, "value": new Item()})); },
    "hash: map date, member of a member": string sub () { return text(f57({"a": 1, "value": new Item()})); },
    "hash: map date, key": string sub () { return text(f58({"a": 1, "value": new Item()})); },
    "hash: map date, index": string sub () { return text(f59({"a": 1, "value": new Item()})); },
    "hash: map date, sum": string sub () { return text(f60({"a": 1, "value": new Item()})); },
    "hash: map date, append": string sub () { return text(f61({"a": 1, "value": new Item()})); },
    "hash: map date, size": string sub () { return text(f62({"a": 1, "value": new Item()})); },
    "hash: map date, condition": string sub () { return text(f63({"a": 1, "value": new Item()})); },
    "hash: map date, argument": string sub () { return text(f64({"a": 1, "value": new Item()})); },
    "hash: map date, list": string sub () { return text(f65({"a": 1, "value": new Item()})); },
    "hash: map if date, member": string sub () { return text(f66({"a": 1, "value": new Item()})); },
    "hash: map if date, key": string sub () { return text(f67({"a": 1, "value": new Item()})); },
    "hash: map if date, sum": string sub () { return text(f68({"a": 1, "value": new Item()})); },
    "hash: map if date, list": string sub () { return text(f69({"a": 1, "value": new Item()})); },
    "hash: map binary, member": string sub () { return text(f70({"a": 1, "value": new Item()})); },
    "hash: map binary, member of a member": string sub () { return text(f71({"a": 1, "value": new Item()})); },
    "hash: map binary, key": string sub () { return text(f72({"a": 1, "value": new Item()})); },
    "hash: map binary, index": string sub () { return text(f73({"a": 1, "value": new Item()})); },
    "hash: map binary, sum": string sub () { return text(f74({"a": 1, "value": new Item()})); },
    "hash: map binary, append": string sub () { return text(f75({"a": 1, "value": new Item()})); },
    "hash: map binary, size": string sub () { return text(f76({"a": 1, "value": new Item()})); },
    "hash: map binary, condition": string sub () { return text(f77({"a": 1, "value": new Item()})); },
    "hash: map binary, argument": string sub () { return text(f78({"a": 1, "value": new Item()})); },
    "hash: map binary, list": string sub () { return text(f79({"a": 1, "value": new Item()})); },
    "hash: map if binary, member": string sub () { return text(f80({"a": 1, "value": new Item()})); },
    "hash: map if binary, key": string sub () { return text(f81({"a": 1, "value": new Item()})); },
    "hash: map if binary, sum": string sub () { return text(f82({"a": 1, "value": new Item()})); },
    "hash: map if binary, list": string sub () { return text(f83({"a": 1, "value": new Item()})); },
    "hash: map list, member": string sub () { return text(f84({"a": 1, "value": new Item()})); },
    "hash: map list, member of a member": string sub () { return text(f85({"a": 1, "value": new Item()})); },
    "hash: map list, key": string sub () { return text(f86({"a": 1, "value": new Item()})); },
    "hash: map list, index": string sub () { return text(f87({"a": 1, "value": new Item()})); },
    "hash: map list, sum": string sub () { return text(f88({"a": 1, "value": new Item()})); },
    "hash: map list, append": string sub () { return text(f89({"a": 1, "value": new Item()})); },
    "hash: map list, size": string sub () { return text(f90({"a": 1, "value": new Item()})); },
    "hash: map list, condition": string sub () { return text(f91({"a": 1, "value": new Item()})); },
    "hash: map list, argument": string sub () { return text(f92({"a": 1, "value": new Item()})); },
    "hash: map list, list": string sub () { return text(f93({"a": 1, "value": new Item()})); },
    "hash: map if list, member": string sub () { return text(f94({"a": 1, "value": new Item()})); },
    "hash: map if list, key": string sub () { return text(f95({"a": 1, "value": new Item()})); },
    "hash: map if list, sum": string sub () { return text(f96({"a": 1, "value": new Item()})); },
    "hash: map if list, list": string sub () { return text(f97({"a": 1, "value": new Item()})); },
    "hash: map hash, member": string sub () { return text(f98({"a": 1, "value": new Item()})); },
    "hash: map hash, member of a member": string sub () { return text(f99({"a": 1, "value": new Item()})); },
    "hash: map hash, key": string sub () { return text(f100({"a": 1, "value": new Item()})); },
    "hash: map hash, index": string sub () { return text(f101({"a": 1, "value": new Item()})); },
    "hash: map hash, sum": string sub () { return text(f102({"a": 1, "value": new Item()})); },
    "hash: map hash, append": string sub () { return text(f103({"a": 1, "value": new Item()})); },
    "hash: map hash, size": string sub () { return text(f104({"a": 1, "value": new Item()})); },
    "hash: map hash, condition": string sub () { return text(f105({"a": 1, "value": new Item()})); },
    "hash: map hash, argument": string sub () { return text(f106({"a": 1, "value": new Item()})); },
    "hash: map hash, list": string sub () { return text(f107({"a": 1, "value": new Item()})); },
    "hash: map if hash, member": string sub () { return text(f108({"a": 1, "value": new Item()})); },
    "hash: map if hash, key": string sub () { return text(f109({"a": 1, "value": new Item()})); },
    "hash: map if hash, sum": string sub () { return text(f110({"a": 1, "value": new Item()})); },
    "hash: map if hash, list": string sub () { return text(f111({"a": 1, "value": new Item()})); },
    "hash: map object, member": string sub () { return text(f112({"a": 1, "value": new Item()})); },
    "hash: map object, member of a member": string sub () { return text(f113({"a": 1, "value": new Item()})); },
    "hash: map object, key": string sub () { return text(f114({"a": 1, "value": new Item()})); },
    "hash: map object, index": string sub () { return text(f115({"a": 1, "value": new Item()})); },
    "hash: map object, sum": string sub () { return text(f116({"a": 1, "value": new Item()})); },
    "hash: map object, append": string sub () { return text(f117({"a": 1, "value": new Item()})); },
    "hash: map object, size": string sub () { return text(f118({"a": 1, "value": new Item()})); },
    "hash: map object, condition": string sub () { return text(f119({"a": 1, "value": new Item()})); },
    "hash: map object, argument": string sub () { return text(f120({"a": 1, "value": new Item()})); },
    "hash: map object, list": string sub () { return text(f121({"a": 1, "value": new Item()})); },
    "hash: map if object, member": string sub () { return text(f122({"a": 1, "value": new Item()})); },
    "hash: map if object, key": string sub () { return text(f123({"a": 1, "value": new Item()})); },
    "hash: map if object, sum": string sub () { return text(f124({"a": 1, "value": new Item()})); },
    "hash: map if object, list": string sub () { return text(f125({"a": 1, "value": new Item()})); },
    "hash: map member, member": string sub () { return text(f126({"a": 1, "value": new Item()})); },
    "hash: map member, member of a member": string sub () { return text(f127({"a": 1, "value": new Item()})); },
    "hash: map member, key": string sub () { return text(f128({"a": 1, "value": new Item()})); },
    "hash: map member, index": string sub () { return text(f129({"a": 1, "value": new Item()})); },
    "hash: map member, sum": string sub () { return text(f130({"a": 1, "value": new Item()})); },
    "hash: map member, append": string sub () { return text(f131({"a": 1, "value": new Item()})); },
    "hash: map member, size": string sub () { return text(f132({"a": 1, "value": new Item()})); },
    "hash: map member, condition": string sub () { return text(f133({"a": 1, "value": new Item()})); },
    "hash: map member, argument": string sub () { return text(f134({"a": 1, "value": new Item()})); },
    "hash: map member, list": string sub () { return text(f135({"a": 1, "value": new Item()})); },
    "hash: map if member, member": string sub () { return text(f136({"a": 1, "value": new Item()})); },
    "hash: map if member, key": string sub () { return text(f137({"a": 1, "value": new Item()})); },
    "hash: map if member, sum": string sub () { return text(f138({"a": 1, "value": new Item()})); },
    "hash: map if member, list": string sub () { return text(f139({"a": 1, "value": new Item()})); },
    "string: map int, member": string sub () { return text(f140("abc")); },
    "string: map int, key": string sub () { return text(f141("abc")); },
    "string: map int, sum": string sub () { return text(f142("abc")); },
    "string: map int, list": string sub () { return text(f143("abc")); },
    "string: map if int, member": string sub () { return text(f144("abc")); },
    "string: map if int, key": string sub () { return text(f145("abc")); },
    "string: map if int, sum": string sub () { return text(f146("abc")); },
    "string: map if int, list": string sub () { return text(f147("abc")); },
    "string: map float, member": string sub () { return text(f148("abc")); },
    "string: map float, key": string sub () { return text(f149("abc")); },
    "string: map float, sum": string sub () { return text(f150("abc")); },
    "string: map float, list": string sub () { return text(f151("abc")); },
    "string: map if float, member": string sub () { return text(f152("abc")); },
    "string: map if float, key": string sub () { return text(f153("abc")); },
    "string: map if float, sum": string sub () { return text(f154("abc")); },
    "string: map if float, list": string sub () { return text(f155("abc")); },
    "string: map bool, member": string sub () { return text(f156("abc")); },
    "string: map bool, key": string sub () { return text(f157("abc")); },
    "string: map bool, sum": string sub () { return text(f158("abc")); },
    "string: map bool, list": string sub () { return text(f159("abc")); },
    "string: map if bool, member": string sub () { return text(f160("abc")); },
    "string: map if bool, key": string sub () { return text(f161("abc")); },
    "string: map if bool, sum": string sub () { return text(f162("abc")); },
    "string: map if bool, list": string sub () { return text(f163("abc")); },
    "string: map string, member": string sub () { return text(f164("abc")); },
    "string: map string, key": string sub () { return text(f165("abc")); },
    "string: map string, sum": string sub () { return text(f166("abc")); },
    "string: map string, list": string sub () { return text(f167("abc")); },
    "string: map if string, member": string sub () { return text(f168("abc")); },
    "string: map if string, key": string sub () { return text(f169("abc")); },
    "string: map if string, sum": string sub () { return text(f170("abc")); },
    "string: map if string, list": string sub () { return text(f171("abc")); },
    "string: map date, member": string sub () { return text(f172("abc")); },
    "string: map date, key": string sub () { return text(f173("abc")); },
    "string: map date, sum": string sub () { return text(f174("abc")); },
    "string: map date, list": string sub () { return text(f175("abc")); },
    "string: map if date, member": string sub () { return text(f176("abc")); },
    "string: map if date, key": string sub () { return text(f177("abc")); },
    "string: map if date, sum": string sub () { return text(f178("abc")); },
    "string: map if date, list": string sub () { return text(f179("abc")); },
    "string: map binary, member": string sub () { return text(f180("abc")); },
    "string: map binary, key": string sub () { return text(f181("abc")); },
    "string: map binary, sum": string sub () { return text(f182("abc")); },
    "string: map binary, list": string sub () { return text(f183("abc")); },
    "string: map if binary, member": string sub () { return text(f184("abc")); },
    "string: map if binary, key": string sub () { return text(f185("abc")); },
    "string: map if binary, sum": string sub () { return text(f186("abc")); },
    "string: map if binary, list": string sub () { return text(f187("abc")); },
    "string: map list, member": string sub () { return text(f188("abc")); },
    "string: map list, key": string sub () { return text(f189("abc")); },
    "string: map list, sum": string sub () { return text(f190("abc")); },
    "string: map list, list": string sub () { return text(f191("abc")); },
    "string: map if list, member": string sub () { return text(f192("abc")); },
    "string: map if list, key": string sub () { return text(f193("abc")); },
    "string: map if list, sum": string sub () { return text(f194("abc")); },
    "string: map if list, list": string sub () { return text(f195("abc")); },
    "string: map hash, member": string sub () { return text(f196("abc")); },
    "string: map hash, key": string sub () { return text(f197("abc")); },
    "string: map hash, sum": string sub () { return text(f198("abc")); },
    "string: map hash, list": string sub () { return text(f199("abc")); },
    "string: map if hash, member": string sub () { return text(f200("abc")); },
    "string: map if hash, key": string sub () { return text(f201("abc")); },
    "string: map if hash, sum": string sub () { return text(f202("abc")); },
    "string: map if hash, list": string sub () { return text(f203("abc")); },
    "string: map object, member": string sub () { return text(f204("abc")); },
    "string: map object, key": string sub () { return text(f205("abc")); },
    "string: map object, sum": string sub () { return text(f206("abc")); },
    "string: map object, list": string sub () { return text(f207("abc")); },
    "string: map if object, member": string sub () { return text(f208("abc")); },
    "string: map if object, key": string sub () { return text(f209("abc")); },
    "string: map if object, sum": string sub () { return text(f210("abc")); },
    "string: map if object, list": string sub () { return text(f211("abc")); },
    "int: map int, member": string sub () { return text(f212(5)); },
    "int: map int, key": string sub () { return text(f213(5)); },
    "int: map int, sum": string sub () { return text(f214(5)); },
    "int: map int, list": string sub () { return text(f215(5)); },
    "int: map if int, member": string sub () { return text(f216(5)); },
    "int: map if int, key": string sub () { return text(f217(5)); },
    "int: map if int, sum": string sub () { return text(f218(5)); },
    "int: map if int, list": string sub () { return text(f219(5)); },
    "int: map float, member": string sub () { return text(f220(5)); },
    "int: map float, key": string sub () { return text(f221(5)); },
    "int: map float, sum": string sub () { return text(f222(5)); },
    "int: map float, list": string sub () { return text(f223(5)); },
    "int: map if float, member": string sub () { return text(f224(5)); },
    "int: map if float, key": string sub () { return text(f225(5)); },
    "int: map if float, sum": string sub () { return text(f226(5)); },
    "int: map if float, list": string sub () { return text(f227(5)); },
    "int: map bool, member": string sub () { return text(f228(5)); },
    "int: map bool, key": string sub () { return text(f229(5)); },
    "int: map bool, sum": string sub () { return text(f230(5)); },
    "int: map bool, list": string sub () { return text(f231(5)); },
    "int: map if bool, member": string sub () { return text(f232(5)); },
    "int: map if bool, key": string sub () { return text(f233(5)); },
    "int: map if bool, sum": string sub () { return text(f234(5)); },
    "int: map if bool, list": string sub () { return text(f235(5)); },
    "int: map string, member": string sub () { return text(f236(5)); },
    "int: map string, key": string sub () { return text(f237(5)); },
    "int: map string, sum": string sub () { return text(f238(5)); },
    "int: map string, list": string sub () { return text(f239(5)); },
    "int: map if string, member": string sub () { return text(f240(5)); },
    "int: map if string, key": string sub () { return text(f241(5)); },
    "int: map if string, sum": string sub () { return text(f242(5)); },
    "int: map if string, list": string sub () { return text(f243(5)); },
    "int: map date, member": string sub () { return text(f244(5)); },
    "int: map date, key": string sub () { return text(f245(5)); },
    "int: map date, sum": string sub () { return text(f246(5)); },
    "int: map date, list": string sub () { return text(f247(5)); },
    "int: map if date, member": string sub () { return text(f248(5)); },
    "int: map if date, key": string sub () { return text(f249(5)); },
    "int: map if date, sum": string sub () { return text(f250(5)); },
    "int: map if date, list": string sub () { return text(f251(5)); },
    "int: map binary, member": string sub () { return text(f252(5)); },
    "int: map binary, key": string sub () { return text(f253(5)); },
    "int: map binary, sum": string sub () { return text(f254(5)); },
    "int: map binary, list": string sub () { return text(f255(5)); },
    "int: map if binary, member": string sub () { return text(f256(5)); },
    "int: map if binary, key": string sub () { return text(f257(5)); },
    "int: map if binary, sum": string sub () { return text(f258(5)); },
    "int: map if binary, list": string sub () { return text(f259(5)); },
    "int: map list, member": string sub () { return text(f260(5)); },
    "int: map list, key": string sub () { return text(f261(5)); },
    "int: map list, sum": string sub () { return text(f262(5)); },
    "int: map list, list": string sub () { return text(f263(5)); },
    "int: map if list, member": string sub () { return text(f264(5)); },
    "int: map if list, key": string sub () { return text(f265(5)); },
    "int: map if list, sum": string sub () { return text(f266(5)); },
    "int: map if list, list": string sub () { return text(f267(5)); },
    "int: map hash, member": string sub () { return text(f268(5)); },
    "int: map hash, key": string sub () { return text(f269(5)); },
    "int: map hash, sum": string sub () { return text(f270(5)); },
    "int: map hash, list": string sub () { return text(f271(5)); },
    "int: map if hash, member": string sub () { return text(f272(5)); },
    "int: map if hash, key": string sub () { return text(f273(5)); },
    "int: map if hash, sum": string sub () { return text(f274(5)); },
    "int: map if hash, list": string sub () { return text(f275(5)); },
    "int: map object, member": string sub () { return text(f276(5)); },
    "int: map object, key": string sub () { return text(f277(5)); },
    "int: map object, sum": string sub () { return text(f278(5)); },
    "int: map object, list": string sub () { return text(f279(5)); },
    "int: map if object, member": string sub () { return text(f280(5)); },
    "int: map if object, key": string sub () { return text(f281(5)); },
    "int: map if object, sum": string sub () { return text(f282(5)); },
    "int: map if object, list": string sub () { return text(f283(5)); },
    "date: map int, member": string sub () { return text(f284(2024-01-02Z)); },
    "date: map int, key": string sub () { return text(f285(2024-01-02Z)); },
    "date: map int, sum": string sub () { return text(f286(2024-01-02Z)); },
    "date: map int, list": string sub () { return text(f287(2024-01-02Z)); },
    "date: map if int, member": string sub () { return text(f288(2024-01-02Z)); },
    "date: map if int, key": string sub () { return text(f289(2024-01-02Z)); },
    "date: map if int, sum": string sub () { return text(f290(2024-01-02Z)); },
    "date: map if int, list": string sub () { return text(f291(2024-01-02Z)); },
    "date: map float, member": string sub () { return text(f292(2024-01-02Z)); },
    "date: map float, key": string sub () { return text(f293(2024-01-02Z)); },
    "date: map float, sum": string sub () { return text(f294(2024-01-02Z)); },
    "date: map float, list": string sub () { return text(f295(2024-01-02Z)); },
    "date: map if float, member": string sub () { return text(f296(2024-01-02Z)); },
    "date: map if float, key": string sub () { return text(f297(2024-01-02Z)); },
    "date: map if float, sum": string sub () { return text(f298(2024-01-02Z)); },
    "date: map if float, list": string sub () { return text(f299(2024-01-02Z)); },
    "date: map bool, member": string sub () { return text(f300(2024-01-02Z)); },
    "date: map bool, key": string sub () { return text(f301(2024-01-02Z)); },
    "date: map bool, sum": string sub () { return text(f302(2024-01-02Z)); },
    "date: map bool, list": string sub () { return text(f303(2024-01-02Z)); },
    "date: map if bool, member": string sub () { return text(f304(2024-01-02Z)); },
    "date: map if bool, key": string sub () { return text(f305(2024-01-02Z)); },
    "date: map if bool, sum": string sub () { return text(f306(2024-01-02Z)); },
    "date: map if bool, list": string sub () { return text(f307(2024-01-02Z)); },
    "date: map string, member": string sub () { return text(f308(2024-01-02Z)); },
    "date: map string, key": string sub () { return text(f309(2024-01-02Z)); },
    "date: map string, sum": string sub () { return text(f310(2024-01-02Z)); },
    "date: map string, list": string sub () { return text(f311(2024-01-02Z)); },
    "date: map if string, member": string sub () { return text(f312(2024-01-02Z)); },
    "date: map if string, key": string sub () { return text(f313(2024-01-02Z)); },
    "date: map if string, sum": string sub () { return text(f314(2024-01-02Z)); },
    "date: map if string, list": string sub () { return text(f315(2024-01-02Z)); },
    "date: map date, member": string sub () { return text(f316(2024-01-02Z)); },
    "date: map date, key": string sub () { return text(f317(2024-01-02Z)); },
    "date: map date, sum": string sub () { return text(f318(2024-01-02Z)); },
    "date: map date, list": string sub () { return text(f319(2024-01-02Z)); },
    "date: map if date, member": string sub () { return text(f320(2024-01-02Z)); },
    "date: map if date, key": string sub () { return text(f321(2024-01-02Z)); },
    "date: map if date, sum": string sub () { return text(f322(2024-01-02Z)); },
    "date: map if date, list": string sub () { return text(f323(2024-01-02Z)); },
    "date: map binary, member": string sub () { return text(f324(2024-01-02Z)); },
    "date: map binary, key": string sub () { return text(f325(2024-01-02Z)); },
    "date: map binary, sum": string sub () { return text(f326(2024-01-02Z)); },
    "date: map binary, list": string sub () { return text(f327(2024-01-02Z)); },
    "date: map if binary, member": string sub () { return text(f328(2024-01-02Z)); },
    "date: map if binary, key": string sub () { return text(f329(2024-01-02Z)); },
    "date: map if binary, sum": string sub () { return text(f330(2024-01-02Z)); },
    "date: map if binary, list": string sub () { return text(f331(2024-01-02Z)); },
    "date: map list, member": string sub () { return text(f332(2024-01-02Z)); },
    "date: map list, key": string sub () { return text(f333(2024-01-02Z)); },
    "date: map list, sum": string sub () { return text(f334(2024-01-02Z)); },
    "date: map list, list": string sub () { return text(f335(2024-01-02Z)); },
    "date: map if list, member": string sub () { return text(f336(2024-01-02Z)); },
    "date: map if list, key": string sub () { return text(f337(2024-01-02Z)); },
    "date: map if list, sum": string sub () { return text(f338(2024-01-02Z)); },
    "date: map if list, list": string sub () { return text(f339(2024-01-02Z)); },
    "date: map hash, member": string sub () { return text(f340(2024-01-02Z)); },
    "date: map hash, key": string sub () { return text(f341(2024-01-02Z)); },
    "date: map hash, sum": string sub () { return text(f342(2024-01-02Z)); },
    "date: map hash, list": string sub () { return text(f343(2024-01-02Z)); },
    "date: map if hash, member": string sub () { return text(f344(2024-01-02Z)); },
    "date: map if hash, key": string sub () { return text(f345(2024-01-02Z)); },
    "date: map if hash, sum": string sub () { return text(f346(2024-01-02Z)); },
    "date: map if hash, list": string sub () { return text(f347(2024-01-02Z)); },
    "date: map object, member": string sub () { return text(f348(2024-01-02Z)); },
    "date: map object, key": string sub () { return text(f349(2024-01-02Z)); },
    "date: map object, sum": string sub () { return text(f350(2024-01-02Z)); },
    "date: map object, list": string sub () { return text(f351(2024-01-02Z)); },
    "date: map if object, member": string sub () { return text(f352(2024-01-02Z)); },
    "date: map if object, key": string sub () { return text(f353(2024-01-02Z)); },
    "date: map if object, sum": string sub () { return text(f354(2024-01-02Z)); },
    "date: map if object, list": string sub () { return text(f355(2024-01-02Z)); },
    "class: map int, member": string sub () { return text(f356(new Item())); },
    "class: map int, key": string sub () { return text(f357(new Item())); },
    "class: map int, sum": string sub () { return text(f358(new Item())); },
    "class: map int, list": string sub () { return text(f359(new Item())); },
    "class: map if int, member": string sub () { return text(f360(new Item())); },
    "class: map if int, key": string sub () { return text(f361(new Item())); },
    "class: map if int, sum": string sub () { return text(f362(new Item())); },
    "class: map if int, list": string sub () { return text(f363(new Item())); },
    "class: map float, member": string sub () { return text(f364(new Item())); },
    "class: map float, key": string sub () { return text(f365(new Item())); },
    "class: map float, sum": string sub () { return text(f366(new Item())); },
    "class: map float, list": string sub () { return text(f367(new Item())); },
    "class: map if float, member": string sub () { return text(f368(new Item())); },
    "class: map if float, key": string sub () { return text(f369(new Item())); },
    "class: map if float, sum": string sub () { return text(f370(new Item())); },
    "class: map if float, list": string sub () { return text(f371(new Item())); },
    "class: map bool, member": string sub () { return text(f372(new Item())); },
    "class: map bool, key": string sub () { return text(f373(new Item())); },
    "class: map bool, sum": string sub () { return text(f374(new Item())); },
    "class: map bool, list": string sub () { return text(f375(new Item())); },
    "class: map if bool, member": string sub () { return text(f376(new Item())); },
    "class: map if bool, key": string sub () { return text(f377(new Item())); },
    "class: map if bool, sum": string sub () { return text(f378(new Item())); },
    "class: map if bool, list": string sub () { return text(f379(new Item())); },
    "class: map string, member": string sub () { return text(f380(new Item())); },
    "class: map string, key": string sub () { return text(f381(new Item())); },
    "class: map string, sum": string sub () { return text(f382(new Item())); },
    "class: map string, list": string sub () { return text(f383(new Item())); },
    "class: map if string, member": string sub () { return text(f384(new Item())); },
    "class: map if string, key": string sub () { return text(f385(new Item())); },
    "class: map if string, sum": string sub () { return text(f386(new Item())); },
    "class: map if string, list": string sub () { return text(f387(new Item())); },
    "class: map date, member": string sub () { return text(f388(new Item())); },
    "class: map date, key": string sub () { return text(f389(new Item())); },
    "class: map date, sum": string sub () { return text(f390(new Item())); },
    "class: map date, list": string sub () { return text(f391(new Item())); },
    "class: map if date, member": string sub () { return text(f392(new Item())); },
    "class: map if date, key": string sub () { return text(f393(new Item())); },
    "class: map if date, sum": string sub () { return text(f394(new Item())); },
    "class: map if date, list": string sub () { return text(f395(new Item())); },
    "class: map binary, member": string sub () { return text(f396(new Item())); },
    "class: map binary, key": string sub () { return text(f397(new Item())); },
    "class: map binary, sum": string sub () { return text(f398(new Item())); },
    "class: map binary, list": string sub () { return text(f399(new Item())); },
    "class: map if binary, member": string sub () { return text(f400(new Item())); },
    "class: map if binary, key": string sub () { return text(f401(new Item())); },
    "class: map if binary, sum": string sub () { return text(f402(new Item())); },
    "class: map if binary, list": string sub () { return text(f403(new Item())); },
    "class: map list, member": string sub () { return text(f404(new Item())); },
    "class: map list, key": string sub () { return text(f405(new Item())); },
    "class: map list, sum": string sub () { return text(f406(new Item())); },
    "class: map list, list": string sub () { return text(f407(new Item())); },
    "class: map if list, member": string sub () { return text(f408(new Item())); },
    "class: map if list, key": string sub () { return text(f409(new Item())); },
    "class: map if list, sum": string sub () { return text(f410(new Item())); },
    "class: map if list, list": string sub () { return text(f411(new Item())); },
    "class: map hash, member": string sub () { return text(f412(new Item())); },
    "class: map hash, key": string sub () { return text(f413(new Item())); },
    "class: map hash, sum": string sub () { return text(f414(new Item())); },
    "class: map hash, list": string sub () { return text(f415(new Item())); },
    "class: map if hash, member": string sub () { return text(f416(new Item())); },
    "class: map if hash, key": string sub () { return text(f417(new Item())); },
    "class: map if hash, sum": string sub () { return text(f418(new Item())); },
    "class: map if hash, list": string sub () { return text(f419(new Item())); },
    "class: map object, member": string sub () { return text(f420(new Item())); },
    "class: map object, key": string sub () { return text(f421(new Item())); },
    "class: map object, sum": string sub () { return text(f422(new Item())); },
    "class: map object, list": string sub () { return text(f423(new Item())); },
    "class: map if object, member": string sub () { return text(f424(new Item())); },
    "class: map if object, key": string sub () { return text(f425(new Item())); },
    "class: map if object, sum": string sub () { return text(f426(new Item())); },
    "class: map if object, list": string sub () { return text(f427(new Item())); },
    "assignment to an int": string sub () { return text(f428({"a": 1})); },
    "assignment to a string": string sub () { return text(f429(5)); },
    "typed argument": string sub () { return text(f430({"a": 1})); },
    "condition not met": string sub () { return text(f431({"a": 1})); },
    "nested map": string sub () { return text(f432(5)); },
    "nested map of a hash": string sub () { return text(f433({"a": 1})); },
    "hash map of a map": string sub () { return text(f434({"a": 1})); },
    "reference": string sub () { return text(f435({"a": 1})); },
    "argument of a method": string sub () { return text(f436({"a": 1})); },
};
sub main() {
    foreach hash<auto> i in (all.pairIterator()) {
        code c = i.value;
        string rv;
        for (int j = 0; j < 3; ++j) {
            try {
                rv = c();
            } catch (hash<ExceptionInfo> ex) {
                rv = ex.err;
            }
        }
        printf("%s: %s\n", i.key, rv);
    }
}
main();
