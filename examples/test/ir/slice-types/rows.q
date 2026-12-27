#!/usr/bin/env qore
# rows.q: slices of sources whose declared type is more than one of string, binary and buffer; each function has a target
# whose type is that of the value that the source holds
# usage: rows.q <rounds>

%modern
%disable-all-warnings

# the parser refuses the target types binary and buffer<int64> here, as it does for x itself: T is not known
class Holder<T> {
    union<string, T> binaryOf(union<string, T> x) { union<string, T> v = x[0..1]; return v; }
    union<binary, T> bufferOf(union<binary, T> x) { union<binary, T> v = x[0..1]; return v; }
    string stringOf(union<string, T> x) { string v = x[0..1]; return v; }
}

buffer<int64> sub ints() { return new buffer<int64>((5, 6, 7)); }

binary sub data_binary(data x, int e) { binary v = x[0..e]; return v; }
binary sub optional_data_binary(*data x, int e) { binary v = x[0..e]; return v; }
string sub data_string(data x, int e) { string v = x[0..e]; return v; }
string sub optional_data_string(*data x, int e) { string v = x[0..e]; return v; }
binary sub data_return(data x, int e) { return x[0..e]; }
binary sub data_open_end(data x) { binary v = x[1..]; return v; }
binary sub data_empty(data x) { binary v = x[7..9]; return v; }
binary sub data_reference(reference<data> x, int e) { binary v = x[0..e]; return v; }
binary sub string_binary(union<string, binary> x, int e) { binary v = x[0..e]; return v; }
string sub string_binary_string(union<string, binary> x, int e) { string v = x[0..e]; return v; }
binary sub binary_string(union<binary, string> x, int e) { binary v = x[0..e]; return v; }
binary sub string_binary_int(union<string, binary, int> x, int e) { binary v = x[0..e]; return v; }
buffer<int64> sub string_buffer(union<string, buffer<int64>> x, int e) { buffer<int64> v = x[0..e]; return v; }
buffer<int64> sub buffer_string(union<buffer<int64>, string> x, int e) { buffer<int64> v = x[0..e]; return v; }
buffer<int64> sub binary_buffer(union<binary, buffer<int64>> x, int e) { buffer<int64> v = x[0..e]; return v; }
binary sub binary_buffer_binary(union<binary, buffer<int64>> x, int e) { binary v = x[0..e]; return v; }

# an operation that only binary data has
string sub data_hex(data x, int e) { return x[0..e].toHex(); }

# a function that takes only one of the types, and variants that are chosen by the slice
string sub only_binary(binary v) { return "binary " + v.toHex(); }
string sub data_argument(data x, int e) { return only_binary(x[0..e]); }
string sub kind(string v) { return "string " + v; }
string sub kind(binary v) { return "binary " + v.toHex(); }
string sub kind(buffer<int64> v) { return "buffer " + v.size(); }
string sub data_variant(data x, int e) { return kind(x[0..e]); }
string sub string_buffer_variant(union<string, buffer<int64>> x, int e) { return kind(x[0..e]); }
string sub binary_buffer_variant(union<binary, buffer<int64>> x, int e) { return kind(x[0..e]); }

# the value has another type than the target: an exception, and never a value of the wrong type
string sub data_wrong(data x, int e) { string v = x[0..e]; return v; }
binary sub string_binary_wrong(union<string, binary> x, int e) { binary v = x[0..e]; return v; }
int sub string_binary_int_wrong(union<string, binary, int> x, int e) { int v = x[0..e]; return v; }
string sub string_buffer_wrong(union<string, buffer<int64>> x, int e) { string v = x[0..e]; return v; }

# sources with one type that can be sliced: the slice has this type
*string sub only_string(*string x, int e) { *string v = x[0..e]; return v; }
*string sub string_int(union<string, int> x, int e) { *string v = x[0..e]; return v; }
*binary sub only_optional_binary(*binary x, int e) { *binary v = x[0..e]; return v; }

string sub text(auto v) {
    switch (v.typeCode()) {
        case NT_BINARY: return "binary " + v.toHex();
        case NT_BUFFER: return sprintf("buffer %y", v.toList());
    }
    return sprintf("%s %y", v.type(), v);
}

sub row(string name, code c) {
    string res;
    try {
        res = text(c());
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    printf("%s: %s\n", name, res);
}

sub rows() {
    binary b = <ab01cd>;
    data d = b;
    Holder<binary> hb();
    Holder<buffer<int64>> hi();
    row("data, binary", auto sub () { return data_binary(b, 1); });
    row("*data, binary", auto sub () { return optional_data_binary(b, 1); });
    row("data, string", auto sub () { return data_string("abc", 1); });
    row("*data, string", auto sub () { return optional_data_string("abc", 1); });
    row("data, return", auto sub () { return data_return(b, 1); });
    row("data, open end", auto sub () { return data_open_end(b); });
    row("data, empty", auto sub () { return data_empty(b); });
    row("reference<data>", auto sub () { return data_reference(\d, 1); });
    row("string or binary, binary", auto sub () { return string_binary(b, 1); });
    row("string or binary, string", auto sub () { return string_binary_string("abc", 1); });
    row("binary or string, binary", auto sub () { return binary_string(b, 1); });
    row("string, binary or int", auto sub () { return string_binary_int(b, 1); });
    row("string or buffer", auto sub () { return string_buffer(ints(), 1); });
    row("buffer or string", auto sub () { return buffer_string(ints(), 1); });
    row("binary or buffer, buffer", auto sub () { return binary_buffer(ints(), 1); });
    row("binary or buffer, binary", auto sub () { return binary_buffer_binary(b, 1); });
    row("string or type parameter, binary", auto sub () { return hb.binaryOf(b); });
    row("string or type parameter, string", auto sub () { return hb.stringOf("abc"); });
    row("binary or type parameter, buffer", auto sub () { return hi.bufferOf(ints()); });
    row("data, hex", auto sub () { return data_hex(b, 1); });
    row("data, argument", auto sub () { return data_argument(b, 1); });
    row("data, variant for binary", auto sub () { return data_variant(b, 1); });
    row("data, variant for string", auto sub () { return data_variant("abc", 1); });
    row("string or buffer, variant for buffer", auto sub () { return string_buffer_variant(ints(), 1); });
    row("string or buffer, variant for string", auto sub () { return string_buffer_variant("abc", 1); });
    row("binary or buffer, variant for buffer", auto sub () { return binary_buffer_variant(ints(), 1); });
    row("data, wrong target", auto sub () { return data_wrong(b, 1); });
    row("string or binary, wrong target", auto sub () { return string_binary_wrong("abc", 1); });
    row("string, binary or int, int target", auto sub () { return string_binary_int_wrong(b, 1); });
    row("string, binary or int, int target, string", auto sub () { return string_binary_int_wrong("123", 1); });
    row("string or buffer, wrong target", auto sub () { return string_buffer_wrong(ints(), 1); });
    row("*string", auto sub () { return only_string("abc", 1); });
    row("string or int", auto sub () { return string_int("abc", 1); });
    row("*binary", auto sub () { return only_optional_binary(b, 1); });
}

for (int r = 0; r < (ARGV[0] ?? "1").toInt(); ++r) {
    rows();
}
