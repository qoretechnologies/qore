# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProvider expression implementations

/* DataProviderExpressions.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! contains all public definitions in the DataProvider module
public namespace DataProvider {

/** @defgroup dataprovider_extended_expressions DataProvider Extended Expression Implementations

    Extended expression implementations for data manipulation, comparison, conversion, and more.

    These expressions are generic and have no external module dependencies (except for serialization
    functions which require the yaml, json, and xml modules respectively).

    @since DataProvider 3.3
*/

#! Eval helper: evaluates a single expression argument
/** @since DataProvider 3.3
*/
auto sub dp_eval_arg(hash<auto> rec, hash<DataProviderExpression> exp, int index,
        *hash<auto> template_context) {
    return AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[index], template_context);
}

#! The size in bytes of the tag in values made with an authenticated cipher
/** @since DataProvider 3.64
*/
const DpCipherTagSize = 16;

#! The size in bytes of the random nonce in values made with an authenticated cipher
/** This size is accepted by all authenticated ciphers that have a nonce

    @since DataProvider 3.64
*/
const DpCipherNonceSize = 12;

#! The size in bytes of the random nonce that is used as additional data with a SIV cipher, which has no nonce
/** RFC 5297 recommends at least 128 bits for a random nonce

    @since DataProvider 3.64
*/
const DpCipherSivNonceSize = 16;

#! Encrypts a value like the \c encrypt expression, which returns the result of this function as a hex string
/** @par Example:
    @code{.py}
binary key = get_random_bytes(32);
binary encrypted = dp_encrypt("aes256", "text", key);
string text = dp_decrypt("aes256", encrypted, key).toString("UTF-8");
    @endcode

    With an authenticated cipher (the \c aead key of @ref Qore::get_cipher_info() "get_cipher_info()" is @ref True; ex:
    \c "aes256", which is AES-256 in GCM mode), the result holds all that @ref dp_decrypt() needs besides the key and
    the \a iv argument:

    |!\a iv|!Result
    |given|the encrypted data, the tag (16 bytes)
    |not given|a random nonce, the encrypted data, the tag (16 bytes)

    The random nonce has 12 bytes.  SIV ciphers (ex: \c "aes-256-siv") have no nonce: for them it has 16 bytes, and it
    is used as additional authenticated data, as the \a iv argument is if it is given.

    With any other cipher, the result is that of @ref Qore::encrypt() "encrypt()": the encrypted data only.  If no \a iv
    argument is given, the default of that function is used, which is always the same; it is too short for some ciphers,
    which raise an exception without one (ex: AES in CBC mode; see @ref initialization_vectors).

    @param cipher the name of the cipher; a short name such as \c "aes256" must be given in lower case (see
    @ref cipher_names)
    @param value the data to encrypt
    @param key the key
    @param iv the initialization vector or nonce; use one only once with a key

    @return the encrypted value

    @throw ENCRYPT-ERROR unknown cipher; invalid key or initialization vector; the cipher cannot be used here, such as
    the ciphers for TLS records

    @note
    - CCM ciphers accept less than 16 MiB of data with a nonce of 12 bytes
    - with random nonces of 12 bytes, do not encrypt more than about 2^32 values with the same key

    @see
    - @ref dp_decrypt()
    - @ref authenticated_encryption

    @since DataProvider 3.64
*/
public binary sub dp_encrypt(string cipher, data value, data key, *data iv) {
    *hash<auto> info = get_cipher_info(cipher);
    if (!info.aead) {
        return encrypt(cipher, value, key, iv);
    }
    if (exists iv && !iv.size()) {
        throw "ENCRYPT-ERROR", sprintf("encrypt: the initialization vector for the algorithm %y is empty", cipher);
    }

    bool siv = info.type == "SIV";
    binary prefix;
    if (!exists iv) {
        prefix = get_random_bytes(siv ? DpCipherSivNonceSize : DpCipherNonceSize);
        iv = prefix;
    }
    binary tag;
    binary encrypted;
    try {
        encrypted = siv
            ? encrypt(cipher, value, key, NOTHING, \tag, DpCipherTagSize, iv)
            : encrypt(cipher, value, key, iv, \tag, DpCipherTagSize);
    } catch (hash<ExceptionInfo> ex) {
        rethrow ex.err, "encrypt: " + ex.desc;
    }
    return prefix + encrypted + tag;
}

#! Decrypts a value like the \c decrypt expression
/** @par Example:
    @code{.py}
string text = dp_decrypt("aes256", encrypted, key).toString("UTF-8");
    @endcode

    With an authenticated cipher, the value must have the form described for @ref dp_encrypt(): the last 16 bytes are
    the tag, and the value starts with the nonce if no \a iv argument is given.  The data is returned only if the tag shows
    that the value, the key and the initialization vector are those of the encryption.

    With any other cipher, the result is that of @ref Qore::decrypt_to_binary() "decrypt_to_binary()".

    @param cipher the name of the cipher; a short name such as \c "aes256" must be given in lower case (see
    @ref cipher_names)
    @param value the encrypted value as binary data; use @ref Qore::parse_hex_string() "parse_hex_string()" for the hex
    string of the \c encrypt expression
    @param key the key
    @param iv the initialization vector or nonce that was given for the encryption; none if none was given then

    @return the decrypted data

    @throw DECRYPT-ERROR unknown cipher; invalid key or initialization vector; the value is too short or not authentic;
    the cipher cannot be used here, such as the ciphers for TLS records

    @see
    - @ref dp_encrypt()
    - @ref authenticated_encryption

    @since DataProvider 3.64
*/
public binary sub dp_decrypt(string cipher, data value, data key, *data iv) {
    *hash<auto> info = get_cipher_info(cipher);
    if (!info.aead) {
        return decrypt_to_binary(cipher, value, key, iv);
    }
    if (exists iv && !iv.size()) {
        throw "DECRYPT-ERROR", sprintf("decrypt: the initialization vector for the algorithm %y is empty", cipher);
    }

    bool siv = info.type == "SIV";
    int nonce_size = exists iv ? 0 : (siv ? DpCipherSivNonceSize : DpCipherNonceSize);
    binary bytes = binary(value);
    int data_size = bytes.size() - nonce_size - DpCipherTagSize;
    if (data_size < 0) {
        throw "DECRYPT-ERROR", sprintf("decrypt: the value has %d byte%s, but a value encrypted with the algorithm %y "
            "%s has at least %d bytes: %sthe tag (%d)", bytes.size(), bytes.size() == 1 ? "" : "s", cipher,
            nonce_size ? "without an initialization vector" : "and an initialization vector",
            nonce_size + DpCipherTagSize, nonce_size ? sprintf("the nonce (%d) and ", nonce_size) : "",
            DpCipherTagSize);
    }
    if (nonce_size) {
        iv = bytes.substr(0, nonce_size);
    }
    binary encrypted = bytes.substr(nonce_size, data_size);
    binary tag = bytes.substr(nonce_size + data_size, DpCipherTagSize);
    try {
        return siv
            ? decrypt_to_binary(cipher, encrypted, key, NOTHING, tag, iv)
            : decrypt_to_binary(cipher, encrypted, key, iv, tag);
    } catch (hash<ExceptionInfo> ex) {
        rethrow ex.err, "decrypt: " + ex.desc;
    }
}

#! Returns why a value cannot be the operand of exists, or nothing if it can
/** The operand of @ref DP_OP_EXISTS is a field reference (<tt>\@a</tt>, <tt>\@a.b</tt>) that can be followed by
    accessors that each read one key (<tt>{b}</tt>, <tt>.b</tt>) or one position (<tt>[0]</tt>, <tt>[-1]</tt>)

    @param operand the operand

    @return the reason the operand is not accepted, as the end of a sentence that starts with "exists", or
    @ref nothing if it is accepted

    @since DataProvider 3.11
*/
*string sub dp_exists_operand_issue(auto operand) {
    if (operand instanceof hash<DataProviderFieldReference>) {
        return;
    }
    if (operand instanceof hash<DataProviderExpression>) {
        switch (operand.exp) {
            case DP_FUNC_KEY:
                if (operand.args.lsize() != 2 || operand.args[1].typeCode() != NT_STRING) {
                    return "takes one key in each key accessor, such as exists @a{b}";
                }
                return dp_exists_operand_issue(operand.args[0]);

            case DP_FUNC_INDEX:
                if (operand.args.lsize() != 2 || operand.args[1].typeCode() != NT_INT) {
                    return "takes one position in each index accessor, such as exists @a[0]";
                }
                return dp_exists_operand_issue(operand.args[0]);

            case DP_FUNC_SLICE:
                return "takes one position in each index accessor, such as exists @a[0], not a range or several "
                    "positions";

            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD:
                return "does not take a wildcard; test each item with any or all, such as any exists @id, @orders";
        }
    }
    return "expects a field reference, such as exists @name";
}

#! Returns True if a record has the field that the operand of exists names, and its value if so
/** @param rec the record
    @param operand the operand of exists, which @ref dp_exists_operand_issue() accepts
    @param value the value of the field, if the record has it

    @return True if the record has the field, also when its value is @ref nothing

    @since DataProvider 3.11
*/
bool sub dp_field_exists_intern(hash<auto> rec, auto operand, reference<auto> value) {
    if (operand instanceof hash<DataProviderFieldReference>) {
        # the path of the field reference, as it is evaluated
        list<string> path = operand.field_path ?? AbstractDataProvider::getFieldPath(operand.field);
        auto v = rec;
        foreach string key in (path) {
            if (v.typeCode() != NT_HASH || !v.hasKey(key)) {
                return False;
            }
            v = v{key};
        }
        value = v;
        return True;
    }
    auto base;
    if (!dp_field_exists_intern(rec, operand.args[0], \base)) {
        return False;
    }
    if (operand.exp == DP_FUNC_KEY) {
        string key = operand.args[1];
        if (base.typeCode() != NT_HASH || !base.hasKey(key)) {
            return False;
        }
        value = base{key};
        return True;
    }
    # an index accessor: a position in a list or a string, negative from the end
    int pos = operand.args[1];
    int size;
    switch (base.typeCode()) {
        case NT_LIST:
            size = base.size();
            break;
        case NT_STRING:
            size = base.length();
            break;
        default:
            return False;
    }
    if (pos < 0) {
        pos += size;
    }
    if (pos < 0 || pos >= size) {
        return False;
    }
    value = base[pos];
    return True;
}

#! Returns True if a record has the field that the operand of exists names, with a value
/** A field whose value is @ref nothing counts as missing, as with Qore's \c exists operator, so that a record that
    lacks a field and the same record in a block (where every row has every field of the block, with no value where
    the record lacks it) give the same result; @ref NULL is a value

    @param rec the record
    @param operand the operand of exists

    @return True if the record has the field with a value other than @ref nothing (also @ref NULL)

    @throw DATA-PROVIDER-EXPRESSION-ERROR the operand is not a field reference with key and index accessors

    @since DataProvider 3.11; DataProvider 3.13: a field with no value counts as missing
*/
bool sub dp_field_exists(hash<auto> rec, auto operand) {
    if (*string issue = dp_exists_operand_issue(operand)) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("exists %s; got %y", issue, operand);
    }
    auto value;
    return dp_field_exists_intern(rec, operand, \value) && exists value;
}

#! Returns the steps of a findIn location
/** The location is the grammar of Qorus's findIn: steps separated by dots, each step possibly ending with an offset in
    a list (<tt>[n]</tt>, negative from the end).  Its escapes are those of a field path
    (@ref AbstractDataProvider::getFieldPath()): <tt>\\.</tt> is a dot and <tt>\\\\</tt> a backslash of a step, so
    that a step ending with a backslash can be followed by another; a backslash before a space is a space,
    <tt>\\[</tt> and <tt>\\]</tt> are brackets of a step and not an offset (<tt>tags\\[0]</tt> is the key
    <tt>tags[0]</tt>), and any other backslash is itself.  A location
    joined from keys escaped with @ref AbstractDataProvider::escapeFieldPathKey() gives the keys back, if no key ends
    with an offset.

    @param str the location, such as \c "account.id" or \c "tags[0]"

    @return a list of steps, each with the \c key to read and an optional \c offset

    @since %DataProvider 3.11
*/
list<hash<auto>> sub dp_find_in_location(string str) {
    list<hash<auto>> rv = ();
    if (str == "") {
        return rv;
    }
    string step = "";
    # the position in the step of its last bracket that was not escaped, or -1
    int open = -1;
    # if the step ends with a bracket that was not escaped
    bool closed = False;
    bool escaped = False;
    foreach string ch in (str.iterator()) {
        if (escaped) {
            escaped = False;
            closed = False;
            if (ch == "." || ch == "\\" || ch == " " || ch == "[" || ch == "]") {
                step += ch;
            } else {
                step += "\\" + ch;
            }
        } else if (ch == "\\") {
            escaped = True;
        } else if (ch == ".") {
            rv += dp_find_in_step(step, open, closed);
            step = "";
            open = -1;
            closed = False;
        } else {
            if (ch == "[") {
                open = step.length();
            }
            closed = ch == "]";
            step += ch;
        }
    }
    if (escaped) {
        step += "\\";
        closed = False;
    }
    rv += dp_find_in_step(step, open, closed);
    return rv;
}

#! Returns a step of a findIn location: its key, and its offset if it ends with one
/** @param step the step, with its escapes read
    @param open the position of the last bracket of the step that was not escaped, or -1
    @param closed if the step ends with a bracket that was not escaped

    @return the step, with the \c key to read and an optional \c offset: <tt>[n]</tt> or <tt>[-n]</tt> at the end of
    the step, both brackets not escaped

    @since %DataProvider 3.11
*/
hash<auto> sub dp_find_in_step(string step, int open, bool closed) {
    if (closed && open >= 0) {
        string offset = step.substr(open + 1, -1);
        if (offset =~ /^-?[0-9]+$/) {
            return {
                "key": step.substr(0, open),
                "offset": offset.toInt(),
            };
        }
    }
    return {
        "key": step,
        "offset": NOTHING,
    };
}

#! Returns the value at a findIn location in an element, as Qorus's findIn reads it
/** - a step with a key reads that key of a hash; a quoted key (\c 'a b' or \c "a b") loses its quotes (the escapes
      of the location, such as \c "\ " for a space, are read by dp_find_in_location())
    - a step with an offset reads that element of a list
    - a step without an offset that reads a list of more than one hash, before the last step, gives the list of the
      values that the rest of the location reads in each hash

    @param value the element
    @param steps the steps returned by dp_find_in_location()
    @param expanded set to @ref True if the value is the list of the values read in a list of hashes

    @return the value, or @ref nothing if the location does not exist in the element

    @since %DataProvider 3.11
*/
auto sub dp_find_in_value(auto value, list<hash<auto>> steps, *reference<bool> expanded) {
    auto v = value;
    foreach hash<auto> step in (steps) {
        if (step.key.val()) {
            string key = step.key;
            if ((key =~ /^'.*'$/) || (key =~ /^".*"$/)) {
                splice key, 0, 1;
                splice key, -1;
            }
            if (!exists v) {
                return;
            }
            int type = v.typeCode();
            if (type != NT_HASH && type != NT_LIST) {
                return;
            }
            if (type == NT_HASH && !v.hasKey(key)) {
                return;
            }
            v = v{key};
            if (!exists v) {
                return;
            }
        }
        if (exists step.offset) {
            if (v.typeCode() != NT_LIST) {
                return;
            }
            v = step.offset < 0 ? v[v.lsize() + step.offset] : v[step.offset];
        } else if (v.lsize() > 1 && v[0].typeCode() == NT_HASH && $# < (steps.size() - 1)) {
            list<hash<auto>> rest = steps[($# + 1)..];
            list<auto> rv = ();
            foreach auto item in (v) {
                bool item_expanded;
                auto result = dp_find_in_value(item, rest, \item_expanded);
                if (item_expanded) {
                    rv += result;
                } else {
                    push rv, result;
                }
            }
            expanded = True;
            return rv;
        }
    }
    return v;
}

#! Returns locale-sensitive string predicate options from an argument value, if present
*hash<auto> sub dp_get_string_predicate_locale_options(auto value, string op) {
    if (!exists value || value.typeCode() != NT_HASH) {
        return;
    }
    if (!value.hasKey("locale") || !exists value.locale || value.locale.typeCode() != NT_STRING) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf(
            "third argument to %y must be a bool ignore-case flag or a locale options hash with a string "
            "`locale` key; got %y", op, value);
    }
    return value;
}

#! The regular expression options for a pattern from dp_get_like_regex(): as with \c LIKE in SQL, a wildcard also
#! matches a line end, and the end of the pattern is the end of the text
const DpLikeRegexOptions = RE_DotAll | RE_DollarEndOnly;

#! Returns the regular expression for a pattern of the expression operator @ref DP_OP_LIKE "like"
/** @param pattern the pattern; \c "%" matches any sequence of characters and \c "_" any single character

    @return a regular expression to be used with @ref DpLikeRegexOptions
*/
string sub dp_get_like_regex(string pattern) {
    # escape all characters with a meaning in a regular expression except % and _
    string re = regex_subst(pattern, "([.*^$+?{}\\[\\]|()\\\\])", "\\\\$1", RE_Global);
    re = regex_subst(re, "_", ".", RE_Global);
    # the empty part after a wildcard at the end is needed too
    list<string> parts = re.split("%", False, True);
    int last = parts.size() - 1;
    if (last < 1) {
        return "^" + re + "$";
    }
    string rv = "^" + parts[0];
    # a part between two wildcards is looked for once, from the end of the one before it: another place for it cannot
    # make the rest match, and trying them all can take exponential time
    for (int i = 1; i < last; ++i) {
        if (parts[i].val()) {
            rv += "(?>.*?" + parts[i] + ")";
        }
    }
    return rv + ".*" + parts[last] + "$";
}

#! Evaluates a locale-sensitive string predicate with an on-demand i18n dependency
#! Returns an operand of a binary operation for arithmetic or comparison with the other operand
/** A float operand is converted to a number with
    @ref DataProvider::DataProvider::floatToNumber() "DataProvider::floatToNumber()" when the other operand is a
    number, so the float is the number that its decimal digits (up to 15 significant digits) give; otherwise the
    operand is returned unchanged.

    @since DataProvider 3.9
*/
auto sub dp_num_operand(auto value, auto other) {
    return (value.typeCode() == NT_FLOAT && other.typeCode() == NT_NUMBER)
        ? DataProvider::floatToNumber(value)
        : value;
}

#! Returns an operand of a comparison with the other operand
/** This is the only place where the digits of a number stand for a float: a float is compared as with dp_num_operand(),
    but a number with a fraction and exactly the digits of the float written with up to 17 digits, such as
    \c number(0.1) for \c 0.1, is equal to the float.  A whole float is compared with its exact value, also
    with an integer.

    A string with a number that has an exponent or more digits than a float holds is compared as a number: the
    conversion to the type of the other operand would make it another number, such as \c 0 for \c "1e-400".

    @since DataProvider 3.44
*/
auto sub dp_cmp_operand(auto value, auto other) {
    if (value.typeCode() == NT_STRING) {
        return dp_cmp_text(value, other);
    }
    if (value.typeCode() != NT_FLOAT) {
        return value;
    }
    if (other.typeCode() == NT_STRING) {
        other = dp_cmp_text(other, value);
    }
    if (other.typeCode() != NT_NUMBER && (other.typeCode() != NT_INT || value.abs() < 1e15)) {
        return value;
    }
    # a whole float with more than 15 digits is compared with its exact value; an infinite float has none
    if (value.abs() >= 1e15 && value == floor(value) && value - value == 0.0) {
        return number(DataProvider::getDecimalFloatText(value));
    }
    # an infinite float and NaN are compared with an integer as they are
    if (other.typeCode() == NT_INT) {
        return value;
    }
    if (other.toFloat() == value && other != floor(other)) {
        # the texts are compared, as a number near the limits of a float is not read back exactly from its text
        string text = DataProvider::getExactNumberText(other);
        foreach string format in ("%.16g", "%.17g") {
            if (text == DataProvider::getExactNumberText(number(sprintf(format, value)))) {
                return other;
            }
        }
    }
    return dp_num_operand(value, other);
}

#! Returns @ref True if a string has up to 15 characters and no exponent, so that a float holds each number in it
bool sub dp_is_short_text(string value) {
    return value.size() <= 15 && value.find("e") < 0 && value.find("E") < 0;
}

#! Returns the numbers that a string stands for in a comparison with a number, or @ref nothing if it is not a number
/** Short text (see dp_is_short_text()) is a number if it has nothing but an optional sign, digits and a decimal point;
    longer text and text with an exponent can also have white space around the number.

    @return a hash with the following keys, or @ref nothing for other text, and for a number that is outside of the
    range of an arbitrary-precision number (see dp_range_order()):
    - \c exact: the number to compare with an integer or a decimal number; an integer if short text has a whole number
    - \c floating: the number to compare with a float: a float for short text
*/
*hash<auto> sub dp_text_numbers(string value) {
    # a search in text with an invalid encoding raises an error
    if (!value.isEncodingValid()) {
        return;
    }
    if (!dp_is_short_text(value)) {
        string trimmed = trim(value);
        if (trimmed !~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?\z/) {
            return;
        }
        if (dp_is_short_text(trimmed)) {
            if (trimmed.find(".") < 0) {
                return {"exact": int(trimmed), "floating": float(trimmed)};
            }
            number n = number(trimmed);
            return {"exact": n == floor(n) ? int(n) : n, "floating": float(trimmed)};
        }
        number n = number(trimmed);
        if (n - n != 0n || (n == 0n && trimmed =~ /^[^eE]*[1-9]/)) {
            return;
        }
        return {"exact": n, "floating": n};
    }
    if (value !~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)\z/) {
        return;
    }
    if (value.find(".") < 0) {
        return {"exact": int(value), "floating": float(value)};
    }
    number n = number(value);
    return {"exact": n == floor(n) ? int(n) : n, "floating": float(value)};
}

#! Returns a string as the number that it stands for in a comparison with a number; otherwise the string
auto sub dp_cmp_text(string value, auto other) {
    switch (other.typeCode()) {
        case NT_INT:
        case NT_NUMBER:
            return dp_text_numbers(value).exact ?? value;
        case NT_FLOAT:
            return dp_text_numbers(value).floating ?? value;
    }
    return value;
}

#! The key of the evaluation context with the numbers of the texts in a condition; template callbacks do not get it
/** The value is a hash with the texts as keys and the results of dp_text_numbers() as values
*/
const DpTextNumbersKey = "dp-text-numbers";

#! Returns the texts in a condition or in a part of one
list<auto> sub dp_get_texts(auto cond) {
    list<auto> rv = ();
    switch (cond.typeCode()) {
        case NT_STRING:
            push rv, cond;
            break;
        case NT_LIST:
            foreach auto value in (cond) {
                if (value.typeCode() == NT_STRING) {
                    push rv, value;
                } else {
                    rv += dp_get_texts(value);
                }
            }
            break;
        case NT_HASH:
            if (!(cond instanceof hash<DataProviderFieldReference>)) {
                foreach hash<auto> i in (cond.pairIterator()) {
                    rv += dp_get_texts(i.value);
                }
            }
            break;
    }
    return rv;
}

#! Returns the evaluation context for a condition that is evaluated for many records
/** Each text that is a number is converted here, once, and not for each record.  The numbers do not change a result: a
    text that is not found in the context is converted when it is compared.
*/
*hash<auto> sub dp_add_text_numbers(*hash<auto> tc, auto cond) {
    hash<auto> numbers = {};
    foreach string text in (dp_get_texts(cond)) {
        if (numbers.hasKey(text)) {
            continue;
        }
        *hash<auto> known = dp_text_numbers(text);
        if (known) {
            numbers{text} = known;
        } else if (text.isEncodingValid() && text.find("e") < 0 && text.find("E") < 0) {
            # Checked once: not a number and cannot be outside number range
            numbers{text} = False;
        }
    }
    return numbers ? (tc ?? {}) + {DpTextNumbersKey: numbers} : tc;
}

#! Returns a text as the number from the evaluation context that it is compared as; any other value unchanged
auto sub dp_known_number(auto value, auto other, *hash<auto> tc) {
    if (value.typeCode() == NT_STRING) {
        auto known = tc{DpTextNumbersKey}{value};
        if (known.typeCode() == NT_HASH) {
            switch (other.typeCode()) {
                case NT_INT:
                case NT_NUMBER:
                    return known.exact;
                case NT_FLOAT:
                    return known.floating;
            }
        }
    }
    return value;
}

#! Returns the order of two values if one is a string with a number that no number can hold, and the other is a number
/** Such a string is nearer to zero than each number that is not zero, or farther from zero than each finite number, so
    its sign gives the order.  It is equal to no number.

    @return -1 if \a a is less than \a b, 1 if it is greater, 0 if \a b is NaN or \a a is, which have no order, or
    @ref nothing if neither value is such a string

    @since DataProvider 3.44
*/
*int sub dp_range_order(auto a, auto b) {
    if (b.typeCode() == NT_STRING) {
        *int order = dp_range_order(b, a);
        return exists order ? -order : NOTHING;
    }
    if (a.typeCode() != NT_STRING || !a.isEncodingValid() || (a.find("e") < 0 && a.find("E") < 0)
            || !DataProvider::isNumberText(a) || !DataProvider::isOutsideNumberRange(a)) {
        return;
    }
    if (b != b) {
        return 0;
    }
    int sign = trim(a)[0] == "-" ? -1 : 1;
    if (number(trim(a)) != 0n) {
        # only an infinite number with the same sign is farther from zero
        return b - b != 0 && (b > 0) == (sign > 0) ? -sign : sign;
    }
    return b == 0 ? sign : (b > 0 ? -1 : 1);
}

#! Uses decimal arithmetic only for numeric pairs containing a number
bool sub dp_decimal_pair(int a, int b) {
    return (a == NT_NUMBER && (b == NT_NUMBER || b == NT_INT || b == NT_FLOAT))
        || (b == NT_NUMBER && (a == NT_INT || a == NT_FLOAT));
}

#! Operand types that pair with text under the numeric-text arithmetic rule (-, *, /, %)
const DpArithTextPartnerTypes = {
    NT_INT: True,
    NT_FLOAT: True,
    NT_NUMBER: True,
    NT_BOOLEAN: True,
    NT_STRING: True,
};

#! Returns @ref True if a pair of operands uses the numeric-text arithmetic rule (-, *, /, %)
bool sub dp_is_arith_text_pair(int at, int bt) {
    return (at == NT_STRING && DpArithTextPartnerTypes{bt})
        || (bt == NT_STRING && DpArithTextPartnerTypes{at});
}

#! Converts a string operand of an arithmetic operator (-, *, /, %) to its numeric value
/** Leading and trailing whitespace is trimmed before calling dp_text_numbers(), leaving dp_text_numbers() unchanged
    so comparison semantics are preserved.

    @param value the text operand
    @param op the arithmetic operator symbol ("-", "*", "/", or "%")
    @param arg_pos 1-based argument position for error reporting
    @param as_float if @ref True, return a float (when the other operand is a float)

    @return an integer, float, or arbitrary-precision number

    @throw DATA-PROVIDER-EXPRESSION-ERROR if \a value is empty or does not represent a number
*/
auto sub dp_arith_text_value(string value, string op, int arg_pos, bool as_float) {
    if (!value.isEncodingValid()) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR",
            sprintf("operator %y argument %d is text that does not represent a number", op, arg_pos);
    }
    string text = (value.encoding() == "UTF-8" || value.encoding() == "US-ASCII")
        ? value
        : convert_encoding(value, "UTF-8");
    string trimmed = trim(text);
    if (!trimmed.val()) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR",
            sprintf("operator %y argument %d cannot be empty text; use nullif(x, \"\") to treat empty text as a "
                "missing value", op, arg_pos);
    }
    *hash<auto> parsed = dp_text_numbers(trimmed);
    if (!parsed) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR",
            sprintf("operator %y argument %d is text that does not represent a number", op, arg_pos);
    }
    if (as_float) {
        return parsed.floating.toFloat();
    }
    auto exact = parsed.exact;
    if (exact.typeCode() == NT_NUMBER && trimmed.find(".") < 0 && trimmed.find("e") < 0 && trimmed.find("E") < 0
            && exact >= MININT && exact <= MAXINT) {
        return int(exact);
    }
    return exact;
}

#! Evaluates -, *, /, or % when at least one operand is a string
auto sub dp_arith_text_op(auto a, auto b, string op, int at, int bt) {
    bool is_float = at == NT_FLOAT || bt == NT_FLOAT;
    if (at == NT_STRING) {
        a = dp_arith_text_value(a, op, 1, is_float);
        at = a.typeCode();
    }
    if (bt == NT_STRING) {
        b = dp_arith_text_value(b, op, 2, is_float);
        bt = b.typeCode();
    }
    if (is_float || at == NT_BUFFER || bt == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, op);
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(at, bt)) {
        switch (op) {
            case "-":
                return decimal_subtract(dp_num_operand(a, b), dp_num_operand(b, a));
            case "*":
                return decimal_multiply(dp_num_operand(a, b), dp_num_operand(b, a));
            case "/":
                return decimal_divide(dp_num_operand(a, b), dp_num_operand(b, a));
            case "%":
                return decimal_modulus(dp_num_operand(a, b), dp_num_operand(b, a));
        }
    }
    switch (op) {
        case "-":
            return a - b;
        case "*":
            return a * b;
        case "/":
            return a / b;
        case "%":
            return a % b;
    }
}

#! Implements expression add with decimal arithmetic for number operands
auto sub dp_add(auto a, auto b) {
    if (a.typeCode() == NT_FLOAT || b.typeCode() == NT_FLOAT || a.typeCode() == NT_BUFFER
            || b.typeCode() == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, "+");
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(a.typeCode(), b.typeCode())) {
        return decimal_add(dp_num_operand(a, b), dp_num_operand(b, a));
    }
    return a + b;
}

#! Implements expression subtract with decimal arithmetic for number operands
auto sub dp_sub(auto a, auto b) {
    int at = a.typeCode();
    int bt = b.typeCode();
    if (at == NT_INT && bt == NT_INT) {
        return a - b;
    }
    if (at == NT_FLOAT || bt == NT_FLOAT || at == NT_BUFFER || bt == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, "-");
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(at, bt)) {
        return decimal_subtract(dp_num_operand(a, b), dp_num_operand(b, a));
    }
    if (dp_is_arith_text_pair(at, bt)) {
        return dp_arith_text_op(a, b, "-", at, bt);
    }
    return a - b;
}

#! Implements expression multiply with decimal arithmetic for number operands
auto sub dp_mul(auto a, auto b) {
    int at = a.typeCode();
    int bt = b.typeCode();
    if (at == NT_INT && bt == NT_INT) {
        return a * b;
    }
    if (at == NT_FLOAT || bt == NT_FLOAT || at == NT_BUFFER || bt == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, "*");
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(at, bt)) {
        return decimal_multiply(dp_num_operand(a, b), dp_num_operand(b, a));
    }
    if (dp_is_arith_text_pair(at, bt)) {
        return dp_arith_text_op(a, b, "*", at, bt);
    }
    return a * b;
}

#! Implements expression divide with decimal arithmetic for number operands
auto sub dp_div(auto a, auto b) {
    int at = a.typeCode();
    int bt = b.typeCode();
    if (at == NT_INT && bt == NT_INT) {
        return a / b;
    }
    if (at == NT_FLOAT || bt == NT_FLOAT || at == NT_BUFFER || bt == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, "/");
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(at, bt)) {
        return decimal_divide(dp_num_operand(a, b), dp_num_operand(b, a));
    }
    if (dp_is_arith_text_pair(at, bt)) {
        return dp_arith_text_op(a, b, "/", at, bt);
    }
    return a / b;
}

#! Implements expression modulus with decimal arithmetic for number operands
auto sub dp_mod(auto a, auto b) {
    int at = a.typeCode();
    int bt = b.typeCode();
    if (at == NT_INT && bt == NT_INT) {
        return a % b;
    }
    if (at == NT_FLOAT || bt == NT_FLOAT || at == NT_BUFFER || bt == NT_BUFFER) {
        auto result = try_decimal_float_op(a, b, "%");
        if (exists result) {
            return result;
        }
    }
    if (dp_decimal_pair(at, bt)) {
        return decimal_modulus(dp_num_operand(a, b), dp_num_operand(b, a));
    }
    if (dp_is_arith_text_pair(at, bt)) {
        return dp_arith_text_op(a, b, "%", at, bt);
    }
    return a % b;
}

#! The type codes of the values that can need a conversion for a comparison with a value of another one of these types
const DpCmpTypeCodes = {
    NT_INT: True,
    NT_FLOAT: True,
    NT_NUMBER: True,
    NT_STRING: True,
};

#! Returns True if a == b, comparing text with a number as the number that it stands for
/** A float is converted to a number when the other value is a number (see dp_cmp_operand())
*/
bool sub dp_eq(auto a, auto b) {
    if (a.typeCode() == b.typeCode() || !DpCmpTypeCodes{a.typeCode()} || !DpCmpTypeCodes{b.typeCode()}) {
        return a == b;
    }
    if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
        *int order = dp_range_order(a, b);
        if (exists order) {
            return False;
        }
        if (a.typeCode() == NT_STRING) {
            a = dp_cmp_text(a, b);
        } else {
            b = dp_cmp_text(b, a);
        }
        # the operators of the language compare text that is not a number
        if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
            return a == b;
        }
    }
    return dp_cmp_operand(a, b) == dp_cmp_operand(b, a);
}

#! Returns True if a < b
/** A float is converted to a number when the other value is a number (see dp_cmp_operand())
*/
bool sub dp_lt(auto a, auto b) {
    if (a.typeCode() == b.typeCode() || !DpCmpTypeCodes{a.typeCode()} || !DpCmpTypeCodes{b.typeCode()}) {
        return a < b;
    }
    if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
        *int order = dp_range_order(a, b);
        if (exists order) {
            return order < 0;
        }
        if (a.typeCode() == NT_STRING) {
            a = dp_cmp_text(a, b);
        } else {
            b = dp_cmp_text(b, a);
        }
        # the operators of the language compare text that is not a number
        if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
            return a < b;
        }
    }
    return dp_cmp_operand(a, b) < dp_cmp_operand(b, a);
}

#! Returns True if a <= b
/** A float is converted to a number when the other value is a number (see dp_cmp_operand())
*/
bool sub dp_le(auto a, auto b) {
    if (a.typeCode() == b.typeCode() || !DpCmpTypeCodes{a.typeCode()} || !DpCmpTypeCodes{b.typeCode()}) {
        return a <= b;
    }
    if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
        *int order = dp_range_order(a, b);
        if (exists order) {
            return order < 0;
        }
        if (a.typeCode() == NT_STRING) {
            a = dp_cmp_text(a, b);
        } else {
            b = dp_cmp_text(b, a);
        }
        # the operators of the language compare text that is not a number
        if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
            return a <= b;
        }
    }
    return dp_cmp_operand(a, b) <= dp_cmp_operand(b, a);
}

#! Returns True if a > b
/** A float is converted to a number when the other value is a number (see dp_cmp_operand())
*/
bool sub dp_gt(auto a, auto b) {
    if (a.typeCode() == b.typeCode() || !DpCmpTypeCodes{a.typeCode()} || !DpCmpTypeCodes{b.typeCode()}) {
        return a > b;
    }
    if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
        *int order = dp_range_order(a, b);
        if (exists order) {
            return order > 0;
        }
        if (a.typeCode() == NT_STRING) {
            a = dp_cmp_text(a, b);
        } else {
            b = dp_cmp_text(b, a);
        }
        # the operators of the language compare text that is not a number
        if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
            return a > b;
        }
    }
    return dp_cmp_operand(a, b) > dp_cmp_operand(b, a);
}

#! Returns True if a >= b
/** A float is converted to a number when the other value is a number (see dp_cmp_operand())
*/
bool sub dp_ge(auto a, auto b) {
    if (a.typeCode() == b.typeCode() || !DpCmpTypeCodes{a.typeCode()} || !DpCmpTypeCodes{b.typeCode()}) {
        return a >= b;
    }
    if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
        *int order = dp_range_order(a, b);
        if (exists order) {
            return order > 0;
        }
        if (a.typeCode() == NT_STRING) {
            a = dp_cmp_text(a, b);
        } else {
            b = dp_cmp_text(b, a);
        }
        # the operators of the language compare text that is not a number
        if (a.typeCode() == NT_STRING || b.typeCode() == NT_STRING) {
            return a >= b;
        }
    }
    return dp_cmp_operand(a, b) >= dp_cmp_operand(b, a);
}

#! Returns True if the value equals an element of the list, as with inlist(), comparing with dp_eq()
/** @param tc the evaluation context, which can have the numbers of the texts in the list
*/
bool sub dp_inlist(auto value, auto values, *hash<auto> tc) {
    # Prepare the left operand only at the first numeric comparison. Text against text still compares the
    # original strings, and a match before the first numeric element needs no conversion (#10228).
    int value_kind = value.typeCode();
    bool text = value_kind == NT_STRING;
    bool floating = value_kind == NT_FLOAT;
    bool large_whole = floating && value.abs() >= 1e15 && value - value == 0.0 && value == floor(value);
    auto prepared;
    bool outside;
    # the numbers that the text stands for, looked for at the first number
    bool text_checked = False;
    *hash<auto> text_numbers;
    foreach auto v in (values) {
        int kind = v.typeCode();
        if (kind == value_kind) {
            if (value == v) {
                return True;
            }
        } else if (text && (kind == NT_INT || kind == NT_NUMBER || kind == NT_FLOAT)) {
            if (!text_checked) {
                text_checked = True;
                outside = exists dp_range_order(value, v);
                text_numbers = outside ? NOTHING : dp_text_numbers(value);
            }
            if (outside) {
                continue;
            }
            auto operand = !text_numbers ? value : (kind == NT_FLOAT ? text_numbers.floating : text_numbers.exact);
            # text that is not a number is compared with the operator of the language
            if (operand == (text_numbers ? dp_cmp_operand(v, operand) : v)) {
                return True;
            }
        } else if (large_whole && (kind == NT_INT || kind == NT_NUMBER)) {
            # For a whole float with at least 16 digits the exact conversion is independent of the other number.
            if (!exists prepared) {
                prepared = dp_cmp_operand(value, v);
            }
            if (prepared == v) {
                return True;
            }
        } else if (floating && kind == NT_NUMBER) {
            # dp_cmp_operand also accepts the 16- or 17-digit form of a fraction that rounds to this float.
            if (v.toFloat() == value && v != floor(v)) {
                if (dp_eq(value, v)) {
                    return True;
                }
            } else {
                if (!exists prepared) {
                    prepared = DataProvider::floatToNumber(value);
                }
                if (prepared == v) {
                    return True;
                }
            }
        } else if (dp_eq(value, dp_known_number(v, value, tc))) {
            return True;
        }
    }
    return False;
}

#! Returns True if there is no value: a missing key, @ref nothing or @ref null
bool sub dp_is_missing(auto value) {
    return !exists value || value === NULL;
}

#! Returns the opposite of a condition; the opposite of an unknown result is unknown
*bool sub dp_not3(*bool value) {
    return exists value ? !value : NOTHING;
}

#! Returns if both conditions are true; one false condition decides, otherwise one unknown gives unknown
*bool sub dp_and3(*bool a, *bool b) {
    if ((exists a && !a) || (exists b && !b)) {
        return False;
    }
    return exists a && exists b ? True : NOTHING;
}

#! Returns if two values are equal, or @ref nothing "NOTHING" (unknown) if one of them is missing
/** @param a the first value
    @param b the second value
    @param asked @ref True if "no value" is written in the condition, which then asks if the other value is missing
    @param tc the evaluation context, which can have the numbers of the texts in the condition
*/
*bool sub dp_eq3(auto a, auto b, bool asked = False, *hash<auto> tc) {
    bool a_missing = !exists a || a === NULL;
    bool b_missing = !exists b || b === NULL;
    if (a_missing || b_missing) {
        return asked ? a_missing && b_missing : NOTHING;
    }
    return tc{DpTextNumbersKey} ? dp_eq(dp_known_number(a, b, tc), dp_known_number(b, a, tc)) : dp_eq(a, b);
}

#! Returns the result of \c nullif: no value if both values are equal, otherwise the first one
/** A missing value is not equal to any other, as in SQL
*/
auto sub dp_nullif(auto value, auto other, *hash<auto> tc) {
    return dp_eq3(value, other, False, tc) ? NOTHING : value;
}

#! Returns if two values are in the given order, or @ref nothing "NOTHING" (unknown) if one of them is missing
*bool sub dp_order3(string op, auto a, auto b, *hash<auto> tc) {
    if (!exists a || !exists b || a === NULL || b === NULL) {
        return;
    }
    if (tc{DpTextNumbersKey}) {
        a = dp_known_number(a, b, tc);
        b = dp_known_number(b, a, tc);
    }
    switch (op) {
        case DP_SEARCH_OP_LT: return dp_lt(a, b);
        case DP_SEARCH_OP_LE: return dp_le(a, b);
        case DP_SEARCH_OP_GT: return dp_gt(a, b);
        case DP_SEARCH_OP_GE: return dp_ge(a, b);
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("operator %y does not compare the order of two values", op);
}

#! Returns if a value is in a list, or @ref nothing "NOTHING" if that is unknown
/** Nothing is in an empty list; otherwise the result is unknown if the value is missing, and if it is not found but
    the list has a missing value.  It is also unknown if there is no list.
*/
*bool sub dp_in3(auto value, auto values, *hash<auto> tc) {
    # without a list there is no answer
    if (!exists values || values === NULL) {
        return;
    }
    softlist<auto> l = values;
    if (!l) {
        return False;
    }
    if (!exists value || value === NULL) {
        return;
    }
    # Scan the list once without copying it: skip missing elements while recording that one was seen
    int value_kind = value.typeCode();
    bool text = value_kind == NT_STRING;
    bool floating = value_kind == NT_FLOAT;
    bool numeric = value_kind == NT_INT || value_kind == NT_NUMBER || floating;
    bool large_whole = floating && value.abs() >= 1e15 && value - value == 0.0 && value == floor(value);
    *hash<auto> known_texts = tc{DpTextNumbersKey};
    auto prepared;
    bool outside;
    bool text_checked = False;
    *hash<auto> text_numbers;
    bool has_missing = False;
    foreach auto v in (l) {
        int kind = v.typeCode();
        if (kind == value_kind) {
            if (value == v) {
                return True;
            }
        } else if (kind == NT_NOTHING || kind == NT_NULL) {
            has_missing = True;
        } else if (text && (kind == NT_INT || kind == NT_NUMBER || kind == NT_FLOAT)) {
            if (!text_checked) {
                text_checked = True;
                outside = exists dp_range_order(value, v);
                text_numbers = outside ? NOTHING : dp_text_numbers(value);
            }
            if (outside) {
                continue;
            }
            auto operand = !text_numbers ? value : (kind == NT_FLOAT ? text_numbers.floating : text_numbers.exact);
            if (operand == (text_numbers ? dp_cmp_operand(v, operand) : v)) {
                return True;
            }
        } else if (kind == NT_STRING && known_texts && exists known_texts{v}) {
            auto entry = known_texts{v};
            if (!numeric || entry === False) {
                if (value == v) {
                    return True;
                }
            } else if (dp_eq(value, floating ? entry.floating : entry.exact)) {
                return True;
            }
        } else if (large_whole && (kind == NT_INT || kind == NT_NUMBER)) {
            if (!exists prepared) {
                prepared = dp_cmp_operand(value, v);
            }
            if (prepared == v) {
                return True;
            }
        } else if (floating && kind == NT_NUMBER) {
            if (v.toFloat() == value && v != floor(v)) {
                if (dp_eq(value, v)) {
                    return True;
                }
            } else {
                if (!exists prepared) {
                    prepared = DataProvider::floatToNumber(value);
                }
                if (prepared == v) {
                    return True;
                }
            }
        } else if (dp_eq(value, dp_known_number(v, value, tc))) {
            return True;
        }
    }
    return has_missing ? NOTHING : False;
}

#! Returns True if an argument of a condition is "no value" as written, or a template reference without a value
/** @param arg the argument as given in the condition
    @param value the value of the argument
*/
bool sub dp_asks_for_missing(auto arg, auto value) {
    if (!dp_is_missing(value)) {
        return False;
    }
    while (arg instanceof hash<DataProviderExpression> && (arg.exp == DP_EXPR_VALUE || arg.exp == DP_EXPR_TEMPLATE)
        && arg.args.size() == 1) {
        arg = arg.args[0];
    }
    return dp_is_missing(arg) || arg instanceof hash<DataProviderTemplateReference>;
}

#! Returns True if an argument of a condition is @ref nothing or @ref null as written
bool sub dp_is_written_missing(auto arg) {
    while (arg instanceof hash<DataProviderExpression> && arg.exp == DP_EXPR_VALUE && arg.args.size() == 1) {
        arg = arg.args[0];
    }
    return dp_is_missing(arg);
}

#! The key of the evaluation context that is set while a condition is evaluated; template callbacks do not get it
/** The value is @ref DpConditionRecord if a key that is not in the record is a missing value in the condition, and
    @ref DpConditionValue otherwise
*/
const DpConditionKey = "dp-condition";

#! The condition is evaluated on a record: a key that is not in the record is a missing value
const DpConditionRecord = "record";

#! The condition is a part of an expression that is evaluated for its value: the record must have the keys
const DpConditionValue = "value";

#! Returns the evaluation context for the parts of a condition
hash<auto> sub dp_condition_context(*hash<auto> tc) {
    return tc{DpConditionKey} ? tc : (tc ?? {}) + {DpConditionKey: DpConditionValue};
}

#! Returns the evaluation context that a template callback gets
*hash<auto> sub dp_callback_context(*hash<auto> tc) {
    if (!tc{DpConditionKey} && !tc{DpTextNumbersKey}) {
        return tc;
    }
    tc -= (DpConditionKey, DpTextNumbersKey);
    return tc ? tc : NOTHING;
}

#! Returns @ref True if an arithmetic operation has no result: in a condition, one of the operands is missing
bool sub dp_no_result(*hash<auto> tc, list<auto> operands) {
    return tc{DpConditionKey} && (any !exists $1 || $1 === NULL, operands);
}

#! The operators with a source that must have a value: a list, a hash or a string
const DpSourceOps = {
    DP_FUNC_INDEX: True, DP_FUNC_SLICE: True, DP_FUNC_KEY: True, DP_FUNC_LIST_WILDCARD: True,
    DP_FUNC_HASH_WILDCARD: True, DP_OP_MAP: True, DP_OP_HASH_MAP: True, DP_OP_SELECT: True, DP_OP_FIRST: True,
    DP_OP_ANY: True, DP_OP_ALL: True, DP_OP_COUNT: True, DP_OP_TAKE: True, DP_OP_DROP: True, DP_OP_TAKEWHILE: True,
    DP_OP_TAKEUNTIL: True,
};

#! The arithmetic operators: in a condition, they have no result without all of their operands
const DpArithmeticOps = {
    DP_OP_PLUS: True,
    DP_OP_MINUS: True,
    DP_OP_MULT: True,
    DP_OP_DIV: True,
    DP_OP_MOD: True,
};

#! The other arguments that must have a value: in a condition, what is converted or measured is not 0 or empty text
const DpValueArgPositions = {
    DP_OP_TO_DATE: (0,), DP_OP_TO_INT: (0,), DP_OP_TO_FLOAT: (0,), DP_OP_TO_NUMBER: (0,), DP_OP_TO_STRING: (0,),
    DP_OP_TO_BOOL: (0,), DP_OP_LENGTH: (0,), DP_OP_SIZE: (0,), DP_OP_FIND_IN: (0, 2), DP_FUNC_FORMAT_NUMBER: (0,),
    DP_FUNC_MAKE_JSON: (0,), DP_FUNC_MAKE_XML: (0,), DP_FUNC_MAKE_YAML: (0,), DP_FUNC_SUBSTR: (0, 1, 2),
};

#! The types of the arguments that must have a value; a missing condition is not true, and other types take no value
const DpValueArgTypes = map {$1: True},
    ("string", "int", "float", "number", "date", "data", "binary", "list<auto>", "hash<auto>");

#! Returns the positions of the arguments that an expression cannot be evaluated without
list<int> sub dp_get_value_args(hash<DataProviderExpressionInfo> info) {
    if (DpArithmeticOps{info.name}) {
        return ();
    }
    return map $#, info.args,
        DpValueArgTypes{$1.type.getName()} || inlist($#, DpValueArgPositions{info.name} ?? ());
}

#! Returns the positions of the arguments that can be left out or have no value: they have a default
list<int> sub dp_get_option_args(hash<DataProviderExpressionInfo> info) {
    list<int> needed = dp_get_value_args(info);
    return map $#, info.args, !inlist($#, needed) && (($1.type.hasType() && !$1.type.isMandatory())
        || exists info.arg_info[$#].default_value);
}

#! Adds the positions of the arguments that need a value to each implementation that is not one of a condition
hash<auto> sub dp_add_value_args(hash<auto> impls) {
    return map {$1.key: $1.value + ($1.value.condition ? {} : (DpSourceOps{$1.key}
        ? {"has_source": True}
        : {"value_args": dp_get_value_args($1.value.exp), "options": dp_get_option_args($1.value.exp)}))},
        impls.pairIterator();
}

#! Evaluates the arguments that an expression in a condition cannot be evaluated without
/** @param expinfo the implementation of the expression, with \c value_args or \c has_source, and for one of the
    application also with \c option_args or \c ternary; see dp_replace_implementation()
    @param fields the fields that the record needs for the arguments; see dp_add_literal()

    @return the arguments with the values that were evaluated, or @ref nothing if one of them is missing
*/
*list<auto> sub dp_eval_value_args(hash<auto> expinfo, hash<auto> rec, hash<DataProviderExpression> exp,
        *hash<auto> tc, reference<*hash<auto>> fields) {
    # the list of the arguments can be declared for expressions only
    list<auto> args = ();
    map (push args, $1), exp.args;
    if (expinfo.ternary) {
        # only the condition is evaluated here; one that is unknown takes the last value, as in this module's own code
        if (args) {
            args[0] = AbstractDataProvider::evalConditionPart(rec, args[0], tc) ?? False;
        }
        return args;
    }
    foreach int i in (expinfo.has_source ? (map $#, args, !DpqlParser::isItemScopedArg(exp, $#))
        : expinfo.value_args) {
        if (i >= args.size()) {
            break;
        }
        # a constant is its own value
        auto value = args[i];
        if (value.typeCode() == NT_HASH) {
            value = AbstractDataProvider::evalGenericExpressionValue(rec, value, tc);
        }
        if (!exists value || value === NULL) {
            # "no value" that is written for the source is a mistake in the condition: the operator raises its error
            if (expinfo.has_source && dp_is_written_missing(exp.args[i])) {
                continue;
            }
            return;
        }
        args[i] = value.typeCode() == NT_HASH ? dp_add_literal(value, i, \fields) : value;
    }
    foreach int i in (expinfo.option_args) {
        if (i >= args.size()) {
            break;
        }
        if (!DpqlParser::isItemScopedArg(exp, i)) {
            args[i] = dp_get_option(dp_eval_arg(rec, exp, i, tc), i, \fields);
        }
    }
    return args;
}

#! Returns an argument for an option that is already evaluated: one that is missing is always @ref nothing "NOTHING"
/** @param value the value of the option
    @param index the position of the argument
    @param fields the field is added here; see dp_add_literal()
*/
auto sub dp_get_option(auto value, int index, reference<*hash<auto>> fields) {
    return dp_is_missing(value) ? NOTHING : dp_add_literal(value, index, \fields);
}

#! Evaluates an argument of a condition: a condition that is compared can be unknown
auto sub dp_eval_arg3(hash<auto> rec, hash<DataProviderExpression> exp, int index, *hash<auto> tc) {
    auto arg = exp.args[index];
    # a constant is its own value, and a field is read
    if (arg.typeCode() != NT_HASH) {
        return arg;
    }
    if (arg instanceof hash<DataProviderFieldReference>) {
        return AbstractDataProvider::evalGenericExpressionValue(rec, arg, tc);
    }
    if (!tc{DpConditionKey}) {
        tc = dp_condition_context(tc);
    }
    return arg instanceof hash<DataProviderExpression>
        ? AbstractDataProvider::evalExpressionInCondition(rec, arg, tc)
        : AbstractDataProvider::evalGenericExpressionValue(rec, arg, tc);
}

#! Evaluates a part of a condition; the result of a condition is @ref nothing "NOTHING" if it is unknown
auto sub dp_eval_in_condition(hash<auto> rec, auto arg, hash<auto> tc) {
    return arg instanceof hash<DataProviderExpression>
        ? AbstractDataProvider::evalExpressionInCondition(rec, arg, tc)
        : AbstractDataProvider::evalGenericExpressionValue(rec, arg, tc);
}

#! Evaluates "not"; one without an argument is not an unknown condition, but an error
*bool sub dp_cond_not(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    if (!exp.args) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y requires 1 argument; got 0", exp.exp);
    }
    return dp_not3(AbstractDataProvider::evalConditionPart(rec, exp.args[0], tc));
}

#! Evaluates "==" as a condition
*bool sub dp_cond_eq(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto arg0 = dp_eval_arg3(rec, exp, 0, tc);
    auto arg1 = dp_eval_arg3(rec, exp, 1, tc);
    return dp_eq3(arg0, arg1, dp_asks_for_missing(exp.args[0], arg0) || dp_asks_for_missing(exp.args[1], arg1),
        tc);
}

#! Evaluates "===" as a condition: values of different types are not equal
/** As with "==", "no value" that is written asks for one; @ref nothing and @ref null have different types
*/
*bool sub dp_cond_absolute_eq(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto arg0 = dp_eval_arg3(rec, exp, 0, tc);
    auto arg1 = dp_eval_arg3(rec, exp, 1, tc);
    if ((dp_is_missing(arg0) || dp_is_missing(arg1)) && !dp_asks_for_missing(exp.args[0], arg0)
        && !dp_asks_for_missing(exp.args[1], arg1)) {
        return;
    }
    return arg0 === arg1;
}

#! Evaluates "<", "<=", ">" or ">=" as a condition
*bool sub dp_cond_order(string op, hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto arg0 = dp_eval_arg3(rec, exp, 0, tc);
    return dp_order3(op, arg0, dp_eval_arg3(rec, exp, 1, tc), tc);
}

#! Evaluates a range as a condition; the upper bound is not evaluated if the value is less than the lower one
/** @param upper_op the operator that compares the value with the upper bound
*/
*bool sub dp_cond_range(string upper_op, hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto arg0 = dp_eval_arg3(rec, exp, 0, tc);
    # the bounds are constants in most conditions
    auto bound = exp.args[1];
    auto lower_val = bound.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, 1, tc) : bound;
    if (!exists arg0 || arg0 === NULL) {
        if (exp.args[2].typeCode() == NT_HASH) {
            dp_eval_arg3(rec, exp, 2, tc);
        }
        return;
    }
    # When arg0 is a string and bounds are numeric, parse arg0 once instead of once per bound
    if (arg0.typeCode() == NT_STRING && exists lower_val && lower_val !== NULL) {
        int lk = lower_val.typeCode();
        if (lk == NT_INT || lk == NT_FLOAT || lk == NT_NUMBER) {
            *int range_ord = dp_range_order(arg0, lower_val);
            if (exists range_ord) {
                if (range_ord <= 0) {
                    return False;
                }
                bound = exp.args[2];
                return dp_order3(upper_op, arg0, bound.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, 2, tc) : bound,
                    tc);
            }
            *hash<auto> tn;
            auto cached = tc{DpTextNumbersKey}{arg0};
            if (cached.typeCode() == NT_HASH) {
                tn = cached;
            } else if (cached !== False) {
                tn = dp_text_numbers(arg0);
            }
            bool lower_ok;
            if (tn) {
                auto op0 = lk == NT_FLOAT ? tn.floating : tn.exact;
                lower_ok = dp_cmp_operand(op0, lower_val) >= dp_cmp_operand(lower_val, op0);
            } else {
                lower_ok = arg0 >= lower_val;
            }
            if (!lower_ok) {
                return False;
            }
            bound = exp.args[2];
            auto upper_val = bound.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, 2, tc) : bound;
            if (!exists upper_val || upper_val === NULL) {
                return;
            }
            int uk = upper_val.typeCode();
            if (uk == NT_INT || uk == NT_FLOAT || uk == NT_NUMBER) {
                if (tn) {
                    auto op0 = uk == NT_FLOAT ? tn.floating : tn.exact;
                    return upper_op == DP_SEARCH_OP_LT
                        ? dp_cmp_operand(op0, upper_val) < dp_cmp_operand(upper_val, op0)
                        : dp_cmp_operand(op0, upper_val) <= dp_cmp_operand(upper_val, op0);
                }
                return upper_op == DP_SEARCH_OP_LT ? arg0 < upper_val : arg0 <= upper_val;
            }
            return dp_order3(upper_op, arg0, upper_val, tc);
        }
    }
    *bool lower = dp_order3(DP_SEARCH_OP_GE, arg0, lower_val, tc);
    if (exists lower && !lower) {
        return False;
    }
    bound = exp.args[2];
    *bool upper = dp_order3(upper_op, arg0, bound.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, 2, tc) : bound, tc);
    # with an unknown lower bound, only a value beyond the upper one decides
    return exists lower || (exists upper && !upper) ? upper : NOTHING;
}

#! Evaluates "in" as a condition
/** Each value argument is evaluated and compared; a single argument that gives a list is expanded.  The expansion must
    happen after the evaluation: the form <tt>(field, list)</tt> can have an argument that gives a list only when it is
    evaluated, for example a template reference.
*/
*bool sub dp_cond_in(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto value = dp_eval_arg3(rec, exp, 0, tc);
    int sz = exp.args.size();
    if (sz == 2) {
        auto arg1 = exp.args[1];
        return dp_in3(value, arg1.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, 1, tc) : arg1, tc);
    }
    list<auto> values = ();
    for (int i = 1; i < sz; ++i) {
        auto arg = exp.args[i];
        push values, arg.typeCode() == NT_HASH ? dp_eval_arg3(rec, exp, i, tc) : arg;
    }
    return dp_in3(value, values, tc);
}

#! Evaluates a comparison of text as a condition: unknown if the text or what it is compared with is missing
/** @param impl the code that compares; it is called with the values in place of the arguments
    @param direct code with the same result as \a impl for two or three arguments; it takes the evaluated values, so
    that no expression is made for them and evaluated again for each record
*/
*bool sub dp_cond_text(code impl, hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc, *code direct) {
    # an expression without a list of arguments is an error
    list<auto> args = exp.args;
    list<auto> values = ();
    *hash<auto> fields;
    foreach int i in (0, 1) {
        auto value = args[i];
        if (value.typeCode() == NT_HASH) {
            value = value instanceof hash<DataProviderFieldReference>
                ? AbstractDataProvider::evalGenericExpressionValue(rec, value, tc)
                : dp_eval_arg3(rec, exp, i, tc);
        }
        if (!exists value || value === NULL) {
            return;
        }
        # a hash is no text; the comparison raises its own error for it
        push values, value.typeCode() == NT_HASH ? dp_add_literal(value, i, \fields) : value;
    }
    if (direct && args.size() <= 3 && !fields) {
        if (args.size() == 2) {
            return direct(values[0], values[1]);
        }
        auto opt = args[2];
        if (opt.typeCode() == NT_HASH) {
            opt = dp_eval_arg(rec, exp, 2, tc{DpConditionKey} ? tc : dp_condition_context(tc));
        }
        return direct(values[0], values[1], opt);
    }
    if (args.size() > 2) {
        # the list of the arguments can be declared for expressions only
        values += (map $1, args)[2..];
    }
    return impl(fields ? dp_add_fields(rec, fields) : rec,
        <DataProviderExpression>{"exp": exp.exp, "args": values},
        tc{DpConditionKey} ? tc : dp_condition_context(tc));
}

#! Returns if the list in the first argument has one of the values, or @ref nothing "NOTHING" if that is unknown
/** As with \c in, the result is unknown without a list, and if no value is found but a value or an element is missing;
    an empty list has none of them.

    @param wanted the values that are looked for
*/
*bool sub dp_cond_list_contains(hash<auto> rec, hash<DataProviderExpression> exp, list<auto> wanted,
        *hash<auto> tc) {
    auto value = dp_eval_arg3(rec, exp, 0, tc);
    if (dp_is_missing(value)) {
        return;
    }
    softlist<auto> l = value;
    if (!l) {
        return False;
    }
    bool unknown = wanted && (any dp_is_missing($1), l);
    foreach auto v in (wanted) {
        if (dp_is_missing(v)) {
            unknown = True;
        } else if (inlist(v, l)) {
            return True;
        }
    }
    return unknown ? NOTHING : False;
}

#! Refuses a value that cannot be a condition: a hash of another type, or a list with elements
/** A list that is written here would be true for every record, whatever its elements are; a field with a list as its
    value is a field reference and is not refused
*/
sub dp_check_condition(auto cond) {
    if (cond.typeCode() == NT_HASH && !(cond instanceof hash<DataProviderExpression>)
        && !(cond instanceof hash<DataProviderFieldReference>)
        && !(cond instanceof hash<DataProviderTemplateReference>)) {
        throw "INVALID-OPERATION", "a hash that is not an expression, a field reference or a template reference "
            "cannot be evaluated as a condition; use AbstractDataProviderRecordIterator::matchGeneric() for a "
            "where hash";
    }
    if (cond.typeCode() == NT_LIST && cond) {
        throw "INVALID-OPERATION", "a list cannot be evaluated as a condition; combine its elements with \"&&\" or "
            "\"||\"";
    }
}

#! How the arguments of a condition that an application replaces are checked for missing values
/** \c "logic": the module's own code is always used; \c "range": the lower bound can decide; \c "text": the first two
    arguments must have a value; \c "list": an element of a list can be missing too; any other condition is a
    comparison of two values
*/
const DpReplacedConditions = {
    DP_OP_AND: "logic", DP_OP_OR: "logic", DP_SEARCH_OP_NOT: "logic",
    DP_SEARCH_OP_BETWEEN: "range", DP_OP_RANGE: "range",
    DP_OP_STARTS_WITH: "text", DP_OP_ENDS_WITH: "text", DP_OP_CONTAINS: "text", DP_OP_CONTAINS_ANY: "text",
    DP_OP_LIKE: "text", DP_SEARCH_OP_REGEX: "text", DP_OP_REGEX_MATCH: "text", DP_OP_REGEX_NMATCH: "text",
    DP_SEARCH_OP_IN: "list", DP_OP_NOT_IN: "list", DP_OP_LIST_CONTAINS: "list", DP_OP_LIST_CONTAINS_ANY: "list",
};

#! Returns the text of the error for a result that the return type of an expression does not accept
string sub dp_result_type_error(hash<DataProviderExpressionInfo> info, string desc) {
    return sprintf("error in return value type %y for %y expression: %s", info.return_type.getName(), info.name,
        desc);
}

#! Returns the implementation of an expression that an application replaces with its own code
/** A condition keeps the rules of this module for missing values: it has the implementation of this module under
    \c own and the one of the application under \c custom, for dp_eval_replaced().  A function that needs a value has
    none in a condition if it is missing.  Only arguments that are written count: one that is left out is for the code
    of the application, which can have a default value for it.

    @param own the module's own implementation
    @param custom the implementation of the application
    @param renamed @ref True if the application uses the definition of the module under a name of its own
*/
hash<auto> sub dp_replace_implementation(hash<auto> own, hash<auto> custom, bool renamed) {
    if (!own.condition) {
        # the code of the module for arithmetic checks its operands itself, so all of them are checked here
        if (own.has_source || DpArithmeticOps{own."exp".name}) {
            return custom + {"has_source": True};
        }
        # under another name, the code can have another use for the first argument
        if (own."exp".name == DP_OP_TERNARY) {
            return renamed ? custom : custom + {"ternary": True};
        }
        return custom + {"value_args": own.value_args, "option_args": own.options ?? own.option_args};
    }
    if (!renamed && DpReplacedConditions{own."exp".name} == "logic") {
        return own;
    }
    return {
        "exp": custom."exp",
        "condition": own.condition,
        "own": own,
        "custom": custom,
        "renamed": renamed,
    };
}

#! Evaluates a condition of this module that an application replaces, and returns the result as one of a condition
*bool sub dp_cond_replaced(hash<auto> expinfo, hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto rv = dp_eval_replaced(expinfo, rec, exp, tc);
    if (dp_is_missing(rv)) {
        return;
    }
    try {
        return expinfo."exp".return_type.acceptsValue(rv) ? True : False;
    } catch (hash<ExceptionInfo> ex) {
        rethrow ex.err, dp_result_type_error(expinfo."exp", ex.desc), ex.arg;
    }
}

#! Evaluates a condition of this module that an application replaces with its own code
/** The arguments are evaluated here, from left to right and each at most once.  If one of them is missing, the result
    is the one of the module's own condition; otherwise the application's code is called with the values.  The second
    text argument is not evaluated if the first one is missing, and the upper bound of a range is not evaluated if the
    value is less than the lower one, as in the module's own conditions.

    Under a name of its own, the application's code can have another meaning, so the module only finds that the result
    is unknown: when an argument is missing, except for an option of a text operator.  An option without a value is
    given as @ref nothing "NOTHING".  The last argument of \c contains-any is an option without a value only if this is
    written; otherwise it can be a text to look for.

    @param expinfo the result of dp_replace_implementation()

    @return the result, or @ref nothing "NOTHING" if it is unknown
*/
auto sub dp_eval_replaced(hash<auto> expinfo, hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    *string kind = DpReplacedConditions{expinfo.own."exp".name};
    # the only text operator with more than one text to look for
    bool contains_any = expinfo.own."exp".name == DP_OP_CONTAINS_ANY;
    list<auto> values = ();
    bool missing = False;
    for (int i = 0; i < exp.args.size(); ++i) {
        auto value = dp_eval_arg3(rec, exp, i, tc);
        if (dp_is_missing(value) && kind == "text" && i > 1
            && (!contains_any || (i == exp.args.size() - 1 && dp_is_written_missing(exp.args[i])))) {
            push values, NOTHING;
            continue;
        }
        push values, value;
        if (dp_is_missing(value) || ((kind == "list" || contains_any) && value.typeCode() == NT_LIST
            && (any dp_is_missing($1), value))) {
            if (expinfo.renamed || (kind == "text" && i < 2 && dp_is_missing(value))) {
                return;
            }
            missing = True;
        }
        if (kind == "range" && i == 1 && !expinfo.renamed) {
            *bool lower = dp_order3(DP_SEARCH_OP_GE, values[0], value);
            if (exists lower && !lower) {
                return False;
            }
        }
    }
    # the values take the place of the arguments
    *hash<auto> fields;
    list<auto> args = ();
    foreach auto value in (values) {
        push args, dp_add_literal(value, $#, \fields, contains_any ? dp_is_written_missing(exp.args[$#])
            : dp_asks_for_missing(exp.args[$#], value));
    }
    hash<DataProviderExpression> call({"exp": exp.exp, "args": args});
    if (missing) {
        return expinfo.own.condition(fields ?? {}, call, dp_condition_context(tc));
    }
    code impl = expinfo.custom.condition ?? expinfo.custom.impl;
    return impl(fields ? dp_add_fields(rec, fields) : rec, call, tc);
}

#! Returns an argument that gives a value that is already evaluated
/** Data that looks like an expression would be evaluated as one.  It is given as a field of the record, and so is a
    missing value, as a written one asks if there is a value.

    @param value the value
    @param index the position of the argument
    @param fields the field is added here; the record needs these fields when the argument is evaluated
    @param asks @ref True if the argument asks if there is a value
*/
auto sub dp_add_literal(auto value, int index, reference<*hash<auto>> fields, bool asks = False) {
    if (asks || (!dp_is_missing(value) && !(value instanceof hash<DataProviderExpression>)
        && !(value instanceof hash<DataProviderFieldReference>)
        && !(value instanceof hash<DataProviderTemplateReference>))) {
        return value;
    }
    string key = "dp-argument-" + index;
    fields{key} = value;
    return <DataProviderFieldReference>{"field": key, "field_path": (key,)};
}

#! Returns a record with more fields; the values of the record can have one type, which the fields do not have
hash<auto> sub dp_add_fields(hash<auto> rec, hash<auto> fields) {
    hash<auto!> rv = {};
    rv += rec;
    rv += fields;
    return rv;
}

bool sub dp_eval_locale_string_predicate(softstring value, string op, softstring needle, hash<auto> options) {
    try {
        load_module("i18n");
    } catch (hash<ExceptionInfo> ex) {
        throw dp_is_ended_error(ex.err) ? ex.err : "DATA-PROVIDER-EXPRESSION-ERROR", sprintf(
            "locale-sensitive string predicate %y requires the i18n module; failed to load it: %s: %s",
            op, ex.err, ex.desc);
    }
    return call_function_args("I18n::string_predicate",
        (string(value), op, string(needle), string(options.locale), options));
}

#! Evaluates a string predicate while preserving legacy bool ignore-case semantics
bool sub dp_eval_string_predicate(hash<auto> rec, hash<DataProviderExpression> exp, string op, *hash<auto> tc) {
    softstring str = dp_eval_arg(rec, exp, 0, tc);
    softstring chars = dp_eval_arg(rec, exp, 1, tc);
    auto options = exp.args.size() > 2 ? dp_eval_arg(rec, exp, 2, tc) : False;
    *hash<auto> locale_options = dp_get_string_predicate_locale_options(options, op);
    if (locale_options) {
        return dp_eval_locale_string_predicate(str, op, chars, locale_options);
    }
    if (options) {
        str = str.upr();
        chars = chars.upr();
    }

    switch (op) {
        case DP_OP_CONTAINS:
            return str.contains(chars);
        case DP_OP_STARTS_WITH:
            return str.startsWith(chars);
        case DP_OP_ENDS_WITH:
            return str.endsWith(chars);
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("unsupported string predicate operator %y", op);
}

#! Compares text with operator @ref DP_OP_STARTS_WITH
bool sub dp_text_starts_with(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    return dp_eval_string_predicate(rec, exp, DP_OP_STARTS_WITH, tc);
}

#! Compares two values as dp_text_starts_with() does
bool sub dp_values_starts_with(auto value, auto text, auto options = False) {
    softstring str = value;
    softstring chars = text;
    if (options) {
        if (options.typeCode() == NT_HASH) {
            *hash<auto> locale_options = dp_get_string_predicate_locale_options(options, DP_OP_STARTS_WITH);
            if (locale_options) {
                return dp_eval_locale_string_predicate(str, DP_OP_STARTS_WITH, chars, locale_options);
            }
        }
        str = str.upr();
        chars = chars.upr();
    } else if (options.typeCode() == NT_HASH) {
        dp_get_string_predicate_locale_options(options, DP_OP_STARTS_WITH);
    }
    return str.startsWith(chars);
}

#! Compares text with operator @ref DP_OP_ENDS_WITH
bool sub dp_text_ends_with(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    return dp_eval_string_predicate(rec, exp, DP_OP_ENDS_WITH, tc);
}

#! Compares two values as dp_text_ends_with() does
bool sub dp_values_ends_with(auto value, auto text, auto options = False) {
    softstring str = value;
    softstring chars = text;
    if (options) {
        if (options.typeCode() == NT_HASH) {
            *hash<auto> locale_options = dp_get_string_predicate_locale_options(options, DP_OP_ENDS_WITH);
            if (locale_options) {
                return dp_eval_locale_string_predicate(str, DP_OP_ENDS_WITH, chars, locale_options);
            }
        }
        str = str.upr();
        chars = chars.upr();
    } else if (options.typeCode() == NT_HASH) {
        dp_get_string_predicate_locale_options(options, DP_OP_ENDS_WITH);
    }
    return str.endsWith(chars);
}

#! Compares text with operator @ref DP_OP_CONTAINS
bool sub dp_text_contains(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    return dp_eval_string_predicate(rec, exp, DP_OP_CONTAINS, tc);
}

#! Compares two values as dp_text_contains() does
bool sub dp_values_contains(auto value, auto text, auto options = False) {
    softstring str = value;
    softstring chars = text;
    if (options) {
        if (options.typeCode() == NT_HASH) {
            *hash<auto> locale_options = dp_get_string_predicate_locale_options(options, DP_OP_CONTAINS);
            if (locale_options) {
                return dp_eval_locale_string_predicate(str, DP_OP_CONTAINS, chars, locale_options);
            }
        }
        str = str.upr();
        chars = chars.upr();
    } else if (options.typeCode() == NT_HASH) {
        dp_get_string_predicate_locale_options(options, DP_OP_CONTAINS);
    }
    return str.contains(chars);
}

#! Evaluates @ref DP_OP_CONTAINS_ANY directly without rebuilding the expression
*bool sub dp_cond_contains_any(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> args = exp.args;
    auto v0 = args[0];
    if (v0.typeCode() == NT_HASH) {
        v0 = v0 instanceof hash<DataProviderFieldReference>
            ? AbstractDataProvider::evalGenericExpressionValue(rec, v0, tc)
            : dp_eval_arg3(rec, exp, 0, tc);
    }
    if (!exists v0 || v0 === NULL) {
        return;
    }
    auto v1 = args[1];
    if (v1.typeCode() == NT_HASH) {
        v1 = v1 instanceof hash<DataProviderFieldReference>
            ? AbstractDataProvider::evalGenericExpressionValue(rec, v1, tc)
            : dp_eval_arg3(rec, exp, 1, tc);
    }
    if (!exists v1 || v1 === NULL) {
        return;
    }
    string str = v0;
    int end = args.size();
    if (end == 2) {
        if (v1.typeCode() != NT_LIST) {
            return str.contains(v1);
        }
        bool has_missing = False;
        foreach auto elem in (v1) {
            if (!exists elem || elem === NULL) {
                has_missing = True;
                continue;
            }
            if (str.contains(elem)) {
                return True;
            }
        }
        return has_missing ? NOTHING : False;
    }
    *hash<auto> cond_tc;
    auto options = False;
    auto tail = args[end - 1];
    if (tail.typeCode() == NT_HASH) {
        cond_tc = tc{DpConditionKey} ? tc : dp_condition_context(tc);
        tail = dp_eval_arg(rec, exp, end - 1, cond_tc);
    }
    bool tail_is_value = False;
    if (!exists tail || tail === NULL) {
        if (!dp_is_written_missing(args[end - 1])) {
            return;
        }
        --end;
    } else if (tail.typeCode() == NT_BOOLEAN || tail.typeCode() == NT_HASH) {
        options = tail;
        --end;
    } else {
        tail_is_value = True;
        --end;
    }
    list<auto!> vals;
    if (end == 2 && !tail_is_value) {
        vals = v1.typeCode() == NT_LIST ? v1 : (v1,);
    } else {
        vals = ();
        push vals, v1;
        for (int i = 2; i < end; ++i) {
            auto a = args[i];
            if (a.typeCode() == NT_HASH) {
                if (!cond_tc) {
                    cond_tc = tc{DpConditionKey} ? tc : dp_condition_context(tc);
                }
                a = dp_eval_arg(rec, exp, i, cond_tc);
            }
            push vals, a;
        }
        if (tail_is_value) {
            push vals, tail;
        }
    }
    *hash<auto> locale_options = options.typeCode() == NT_HASH
        ? dp_get_string_predicate_locale_options(options, DP_OP_CONTAINS_ANY) : NOTHING;
    bool has_missing = False;
    if (locale_options) {
        foreach auto elem in (vals) {
            if (!exists elem || elem === NULL) {
                has_missing = True;
                continue;
            }
            softstring chars = elem;
            if (dp_eval_locale_string_predicate(str, DP_OP_CONTAINS, chars, locale_options)) {
                return True;
            }
        }
        return has_missing ? NOTHING : False;
    }
    if (options) {
        str = str.upr();
        foreach auto elem in (vals) {
            if (!exists elem || elem === NULL) {
                has_missing = True;
                continue;
            }
            if (str.contains(elem.upr())) {
                return True;
            }
        }
        return has_missing ? NOTHING : False;
    }
    foreach auto elem in (vals) {
        if (!exists elem || elem === NULL) {
            has_missing = True;
            continue;
        }
        if (str.contains(elem)) {
            return True;
        }
    }
    return has_missing ? NOTHING : False;
}

#! Compares text with operator @ref DP_OP_CONTAINS_ANY; unknown if no text is found and one to look for is missing
/** The result is also unknown if the last argument has no value and this is not written: it can be a text or the option
*/
*bool sub dp_text_contains_any(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    string str = dp_eval_arg(rec, exp, 0, tc);
    hash<auto> parsed_args = dp_eval_contains_any_args(rec, exp, tc);
    if (parsed_args.unknown) {
        return;
    }
    auto elems = map $1, parsed_args.values, !dp_is_missing($1);
    auto not_found = elems.size() == parsed_args.values.size() ? False : NOTHING;
    auto options = parsed_args.options;
    *hash<auto> locale_options = dp_get_string_predicate_locale_options(options, DP_OP_CONTAINS_ANY);
    if (locale_options) {
        foreach softstring chars in (elems) {
            if (dp_eval_locale_string_predicate(str, DP_OP_CONTAINS, chars, locale_options)) {
                return True;
            }
        }
        return not_found;
    }
    if (options) {
        str = str.upr();
        elems = map $1.upr(), elems;
    }
    return (any str.contains($1), elems) ? True : not_found;
}

#! Compares text with operator @ref DP_OP_LIKE
bool sub dp_text_like(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    string str = dp_eval_arg(rec, exp, 0, tc);
    string pattern = dp_eval_arg(rec, exp, 1, tc);
    int opts = DpLikeRegexOptions;
    if (dp_eval_arg(rec, exp, 2, tc)) {
        opts |= RE_Caseless;
    }
    return regex(str, dp_get_like_regex(pattern), opts);
}

#! Compares two values as dp_text_like() does
bool sub dp_values_like(auto value, auto text, auto ic = False) {
    string str = value;
    string pattern = text;
    int opts = DpLikeRegexOptions;
    if (ic) {
        opts |= RE_Caseless;
    }
    return regex(str, dp_get_like_regex(pattern), opts);
}

#! Compares text with operator @ref DP_OP_REGEX_MATCH
bool sub dp_text_regex_match(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    string str = dp_eval_arg(rec, exp, 0, tc);
    string pattern = dp_eval_arg(rec, exp, 1, tc);
    int opts = 0;
    if (*list<auto> options = dp_eval_arg(rec, exp, 2, tc)) {
        opts = foldl $1 | $2, (map RegexOpts{$1}, options);
    }
    return regex(str, dp_optimize_like_regex(pattern, opts), opts);
}

#! Compares two values as dp_text_regex_match() does
bool sub dp_values_regex_match(auto value, auto pat, auto opt_arg = NOTHING) {
    string str = value;
    string pattern = pat;
    int opts = 0;
    if (*list<auto> options = opt_arg) {
        opts = foldl $1 | $2, (map RegexOpts{$1}, options);
    }
    return regex(str, dp_optimize_like_regex(pattern, opts), opts);
}

#! Compares text with operator @ref DP_OP_REGEX_NMATCH
bool sub dp_text_regex_nmatch(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    string str = dp_eval_arg(rec, exp, 0, tc);
    string pattern = dp_eval_arg(rec, exp, 1, tc);
    int opts = 0;
    if (*list<auto> options = dp_eval_arg(rec, exp, 2, tc)) {
        opts = foldl $1 | $2, (map RegexOpts{$1}, options);
    }
    return !regex(str, dp_optimize_like_regex(pattern, opts), opts);
}

#! Compares two values as dp_text_regex_nmatch() does
bool sub dp_values_regex_nmatch(auto value, auto pat, auto opt_arg = NOTHING) {
    return !dp_values_regex_match(value, pat, opt_arg);
}

#! Normalizes one list argument or repeated arguments into a list of values
/** @since DataProvider 3.5
*/
list<auto> sub dp_flatten_any_args(list<auto> values) {
    if (values.size() == 1 && values[0].typeCode() == NT_LIST) {
        return values[0];
    }
    return values;
}

#! Evaluates expression arguments and normalizes one list argument or repeated arguments into a list
/** @since DataProvider 3.5
*/
list<auto> sub dp_eval_varargs_list(hash<auto> rec, hash<DataProviderExpression> exp, int start, int end,
        *hash<auto> tc) {
    list<auto> values;
    for (int i = start; i < end; ++i) {
        push values, dp_eval_arg(rec, exp, i, tc);
    }
    return dp_flatten_any_args(values);
}

#! Evaluates contains-any value arguments and separates an optional bool/locale-options argument
/** @since DataProvider 3.5
*/
hash<auto> sub dp_eval_contains_any_args(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto options = False;
    int end = exp.args.size();
    if (end > 2) {
        auto tail = dp_eval_arg(rec, exp, end - 1, tc);
        if (dp_is_missing(tail)) {
            # written without a value, the option is not set; otherwise nobody knows what is missing
            if (!dp_is_written_missing(exp.args[end - 1])) {
                return {"unknown": True};
            }
            --end;
        } else if (tail.typeCode() == NT_BOOLEAN || tail.typeCode() == NT_HASH) {
            options = tail;
            --end;
        } else {
            # the last argument is a value to look for, and it is evaluated already
            return {
                "values": (map dp_eval_arg(rec, exp, $1, tc), xrange(1, end - 1)) + (tail,),
                "options": options,
            };
        }
    }
    return {"values": dp_eval_varargs_list(rec, exp, 1, end, tc), "options": options};
}

#! Returns the per-element record used by list-source streaming operators
hash<auto> sub dp_stream_list_record(auto elem) {
    return elem.typeCode() == NT_HASH ? elem : {"value": elem};
}

#! Returns the per-entry record used by hash-source streaming operators
hash<auto> sub dp_stream_hash_record(string key, auto value) {
    return {"key": key, "value": value};
}

#! Returns the template context that an item-scoped argument is evaluated with
/** The body, filter, key, value and predicate expressions of the streaming operators and the expression after a
    wildcard (the arguments that @ref DpqlParser::isItemScopedArg() reports) are evaluated with the current item
    as \c item, its zero-based position as \c index and the size of the source as \c size in the template
    context, so that <tt>$local:item</tt>, <tt>$local:index</tt> and <tt>$local:size</tt> refer to them; the other
    values of the caller's template context are kept.  The context is a new hash for each item, so a nested
    operator's values are not seen after it is done and the caller's context is never changed, also when an
    expression raises an error.

    @param tc the caller's template context
    @param item the item: a list element, or the \c key / \c value entry of a hash
    @param index the zero-based position of the item in the source
    @param size the number of items in the source

    @return the template context for the item

    @since DataProvider 3.11
*/
hash<auto> sub dp_item_context(*hash<auto> tc, auto item, int index, int size) {
    return (tc ?? {}) + {
        "item": item,
        "index": index,
        "size": size,
    };
}

#! Evaluates an optional streaming predicate against an iteration record
bool sub dp_stream_accept(hash<auto> iter_rec, *auto predicate, *hash<auto> tc) {
    # a predicate is a condition: an item for which it is unknown is not accepted
    return !exists predicate || dp_eval_in_condition(iter_rec, predicate,
        tc{DpConditionKey} ? tc : dp_condition_context(tc)).toBool();
}

#! Raises a consistent streaming-operator source type error
sub dp_stream_source_error(string op, auto source) {
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf(
        "%s source must be a list or hash, got %s", op, source.fullType());
}

#! Validates a non-negative item count for streaming window operators
int sub dp_stream_non_negative_count(string op, auto value) {
    int count = value;
    if (count < 0) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf(
            "%s count must be non-negative, got %d", op, count);
    }
    return count;
}

#! Evaluates a map body for each item of an evaluated source; the implementation of the map operator
/** Each result is one element of the list returned, also when it is itself a list, so that a body that gives a list
    gives a list of lists

    @param source the evaluated source: a list or a hash
    @param body the expression evaluated for each item: a list element that is a hash is the record that it is
    evaluated on, another list element is \c value in it, and a hash entry gives \c key and \c value
    @param filter an optional condition; only the items for which it is true are mapped
    @param tc the template context

    @return the result for each item that the filter accepts

    @throw DATA-PROVIDER-EXPRESSION-ERROR the source is not a list or a hash

    @since DataProvider 3.10
*/
list<auto> sub dp_map_source(auto source, auto body, *auto filter, *hash<auto> tc) {
    list<auto> result = ();
    switch (source.typeCode()) {
        case NT_LIST: {
            int size = source.size();
            foreach auto elem in (cast<list>(source)) {
                hash<auto> iter_rec = dp_stream_list_record(elem);
                hash<auto> item_tc = dp_item_context(tc, elem, $#, size);
                if (!dp_stream_accept(iter_rec, filter, item_tc)) {
                    continue;
                }
                push result, AbstractDataProvider::evalGenericExpressionValue(iter_rec, body, item_tc);
            }
            break;
        }
        case NT_HASH: {
            int size = source.size();
            foreach string key in (cast<hash>(source).keys()) {
                hash<auto> iter_rec = dp_stream_hash_record(key, source{key});
                hash<auto> item_tc = dp_item_context(tc, iter_rec, $#, size);
                if (!dp_stream_accept(iter_rec, filter, item_tc)) {
                    continue;
                }
                push result, AbstractDataProvider::evalGenericExpressionValue(iter_rec, body, item_tc);
            }
            break;
        }
        default:
            dp_stream_source_error(DP_OP_MAP, source);
    }
    return result;
}

#! The key of the record that a list wildcard evaluates its item accessors on; the record holds only the item
const DpWildcardItemKey = "$dpql-wildcard-item";

#! Returns True if the body of a list wildcard applies its accessors to the item itself
/** The accessors after <tt>[*]</tt> apply to the item itself when they do not start with a field: the innermost base of
    the accessor chain is then @ref DP_FUNC_WILDCARD_ITEM.  Otherwise the body is evaluated as the body of
    \c map is.

    @param body the expression evaluated for each item of the wildcard

    @return True if the accessors apply to the item itself

    @since DataProvider 3.10
*/
bool sub dp_wildcard_item_body(auto body) {
    while (body instanceof hash<DataProviderExpression>) {
        switch (body.exp) {
            case DP_FUNC_WILDCARD_ITEM:
                return True;
            case DP_FUNC_INDEX:
            case DP_FUNC_SLICE:
            case DP_FUNC_KEY:
            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD:
                if (!body.args) {
                    return False;
                }
                body = body.args[0];
                continue;
        }
        return False;
    }
    return False;
}

#! Evaluates the accessors of a list wildcard on each item of an evaluated source
/** A list element is the item, and a hash entry gives a \c key / \c value record, as for the other streaming
    operators.  Each result is one element of the list returned.

    @param source the evaluated source: a list or a hash
    @param body the accessors, starting from @ref DP_FUNC_WILDCARD_ITEM
    @param tc the template context

    @return the result for each item

    @throw DATA-PROVIDER-EXPRESSION-ERROR the source is not a list or a hash, as from \c map

    @since DataProvider 3.10
*/
list<auto> sub dp_wildcard_items(auto source, auto body, *hash<auto> tc) {
    bool item_only = body instanceof hash<DataProviderExpression> && body.exp == DP_FUNC_WILDCARD_ITEM;
    list<auto> result = ();
    switch (source.typeCode()) {
        case NT_LIST: {
            if (item_only) {
                return source;
            }
            int size = source.size();
            foreach auto elem in (cast<list>(source)) {
                push result, AbstractDataProvider::evalGenericExpressionValue({DpWildcardItemKey: elem}, body,
                    dp_item_context(tc, elem, $#, size));
            }
            break;
        }
        case NT_HASH: {
            int size = source.size();
            foreach string key in (cast<hash>(source).keys()) {
                hash<auto> item = dp_stream_hash_record(key, source{key});
                push result, item_only
                    ? item
                    : AbstractDataProvider::evalGenericExpressionValue({DpWildcardItemKey: item}, body,
                        dp_item_context(tc, item, $#, size));
            }
            break;
        }
        default:
            dp_stream_source_error(DP_OP_MAP, source);
    }
    return result;
}

#! Validates a list source before applying a DPQL list function
list<auto> sub dp_list_source(string name, auto source) {
    if (source.typeCode() != NT_LIST) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a list, got %s", name, source.fullType());
    }
    return source;
}

#! Parses an optional field path once for the entire list
list<hash<auto>> sub dp_list_path(string name, auto path) {
    if (exists path && path.typeCode() != NT_STRING) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a string field path, got %s", name,
            path.fullType());
    }
    return dp_find_in_location(path ?? "");
}

#! Selects a common comparison type and rejects a mixture of unrelated types
int sub dp_list_value_type(string name, int common, auto value, bool numeric_only) {
    int kind = value.typeCode();
    if (inlist(kind, (NT_INT, NT_FLOAT, NT_NUMBER)) && common != NT_DATE && common != NT_STRING) {
        return common == NT_NUMBER || kind == NT_NUMBER ? NT_NUMBER
            : common == NT_FLOAT || kind == NT_FLOAT ? NT_FLOAT : NT_INT;
    }
    if (!numeric_only && (kind == NT_DATE || kind == NT_STRING) && (common == NT_NOTHING || common == kind)) {
        return kind;
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects %s, got element of type %s", name,
        numeric_only ? "numeric values" : "all numeric values, all dates, or all strings", value.fullType());
}

#! Converts numeric values to their common type using DPQL's decimal conversion for floats
auto sub dp_list_promote(auto value, int common) {
    if (common == NT_NUMBER) {
        return value.typeCode() == NT_FLOAT ? DataProvider::floatToNumber(value) : value.toNumber();
    }
    return common == NT_FLOAT ? value.toFloat() : value;
}

#! Reduces present values at an optional path in a list
auto sub dp_list_reduce(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    string name = exp.exp;
    list<auto> source = dp_list_source(name, dp_eval_arg(rec, exp, 0, tc));
    if (name == DP_FUNC_PERCENTILE) {
        auto p = dp_eval_arg(rec, exp, 1, tc);
        if (!inlist(p.typeCode(), (NT_INT, NT_FLOAT, NT_NUMBER))) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("percentile expects a numeric percentage, got %s",
                p.fullType());
        }
        if ((p.typeCode() != NT_INT && (p.nanp() || p.infp())) || p < 0 || p > 100) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", "percentile expects a finite percentage from 0 to 100";
        }
        return dp_reduce_values(name, source, dp_list_path(name, dp_eval_arg(rec, exp, 2, tc)),
            dp_list_promote(p, NT_NUMBER));
    }
    return dp_reduce_values(name, source, dp_list_path(name, dp_eval_arg(rec, exp, 1, tc)));
}

#! Compares scalar arguments using the same promotion and absence rules as list extrema
auto sub dp_scalar_extreme(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> values = map AbstractDataProvider::evalGenericExpressionValue(rec, $1, tc), exp.args;
    return dp_reduce_values(exp.exp, values, ());
}

#! Returns an integral result as an integer when it fits
auto sub dp_list_numeric_result(auto value, int common) {
    if (common == NT_INT && value >= MININT && value <= MAXINT && value == value.toInt()) {
        return value.toInt();
    }
    return value;
}

#! Finds the requested rank in promoted numeric values, interpolating between neighboring ranks
auto sub dp_list_percentile(list<auto> values, int common, number percentage) {
    list<auto> sorted = sort(map dp_list_promote($1, common), values);
    # Keep the rank scaled by 100 until the last division. Integral weights and integral
    # observations then give an exact integer whenever the interpolated value is integral.
    number scaled_rank = decimal_multiply(percentage, sorted.size() - 1);
    int lower = floor(decimal_divide(scaled_rank, 100)).toInt();
    number weight = decimal_subtract(scaled_rank, 100n * lower);
    auto left = sorted[lower];
    if (!weight) {
        return left;
    }
    auto right = sorted[lower + 1];
    if (common == NT_NUMBER) {
        return decimal_divide(decimal_add(decimal_multiply(left, decimal_subtract(100, weight)),
            decimal_multiply(right, weight)), 100);
    }
    if (weight == 50n) {
        # Preserve median arithmetic, including float rounding and overflow behavior.
        if (common == NT_FLOAT) {
            float sum = left + right;
            return sum.infp() ? left / 2.0 + right / 2.0 : sum / 2.0;
        }
        return dp_list_numeric_result((left.toNumber() + right.toNumber()) / 2, common);
    }
    number result = (left.toNumber() * (100n - weight) + right.toNumber() * weight) / 100n;
    return common == NT_FLOAT ? result.toFloat() : dp_list_numeric_result(result, common);
}

#! Applies a reducer to a list of already evaluated values
auto sub dp_reduce_values(string name, list<auto> source, list<hash<auto>> path, number percentage = 50n) {
    bool numeric_only = name == DP_FUNC_SUM || name == DP_FUNC_AVG || name == DP_FUNC_MEDIAN || name == DP_FUNC_PERCENTILE;
    list<auto> values = ();
    int common = NT_NOTHING;
    foreach auto item in (source) {
        auto value = dp_find_in_value(item, path);
        if (exists value && value.typeCode() != NT_NULL) {
            common = dp_list_value_type(name, common, value, numeric_only);
            push values, value;
        }
    }
    if (!values.size()) {
        return name == DP_FUNC_SUM ? 0 : NOTHING;
    }
    if (!numeric_only) {
        bool minimum = name == DP_FUNC_MIN || name == DP_FUNC_LEAST;
        auto best = dp_list_promote(values[0], common);
        foreach auto item in (values) {
            auto value = dp_list_promote(item, common);
            if (minimum ? value < best : value > best) {
                best = value;
            }
        }
        return best;
    }
    if (name == DP_FUNC_MEDIAN || name == DP_FUNC_PERCENTILE) {
        return dp_list_percentile(values, common, percentage);
    }
    if (common == NT_NUMBER) {
        number sum = 0n;
        foreach auto value in (values) {
            sum = decimal_add(sum, dp_list_promote(value, common));
        }
        return name == DP_FUNC_AVG ? decimal_divide(sum, values.size()) : sum;
    }
    # Accumulate integer inputs as numbers so an intermediate sum cannot wrap.
    auto total = common == NT_FLOAT ? 0.0 : 0n;
    foreach auto value in (values) {
        total += dp_list_promote(value, common);
    }
    if (name == DP_FUNC_AVG) {
        if (common == NT_FLOAT && total.infp()) {
            # The total can exceed the float range even when the mean fits.
            number wide = 0n;
            foreach auto value in (values) {
                wide += value.toNumber();
            }
            return (wide / values.size()).toFloat();
        }
        total /= values.size();
    }
    return dp_list_numeric_result(total, common);
}

#! Selects an original element in one pass, retaining the first on ties
auto sub dp_list_extreme_by(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    auto location = dp_eval_arg(rec, exp, 1, tc);
    if (location.typeCode() != NT_STRING) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a string field path, got %s", exp.exp,
            location.fullType());
    }
    list<hash<auto>> path = dp_find_in_location(location);
    bool minimum = exp.exp == DP_FUNC_MIN_BY;
    int common = NT_NOTHING;
    hash<auto> best_key = {};
    hash<auto> best_item = {};
    foreach auto item in (source) {
        auto key = dp_find_in_value(item, path);
        if (!exists key || key === NULL) {
            continue;
        }
        common = dp_list_value_type(exp.exp, common, key, False);
        # A later number can change numeric ordering and ties by promoting the entire list.
        # Keep the first winner under both possible orders until the final type is known.
        list<int> orders = common == NT_INT || common == NT_FLOAT ? (NT_FLOAT, NT_NUMBER) : (common,);
        foreach int order in (orders) {
            auto value = dp_list_promote(key, order);
            if (!best_key.hasKey(order) || (minimum ? value < best_key{order} : value > best_key{order})) {
                best_key{order} = value;
                best_item{order} = item;
            }
        }
    }
    return best_item{common == NT_INT ? NT_NUMBER : common};
}

#! Returns distinct projected values in source order, using strict equality
list<auto> sub dp_list_distinct(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    list<hash<auto>> path = dp_list_path(exp.exp, dp_eval_arg(rec, exp, 1, tc));
    list<auto> result = ();
    hash<string, bool> seen;
    list<auto> other = ();
    foreach auto item in (source) {
        auto value = dp_find_in_value(item, path);
        if (!exists value || value === NULL) {
            continue;
        }
        # Use exact string keys for common identifiers. Other types use Qore strict equality directly.
        if (value.typeCode() == NT_STRING || value.typeCode() == NT_INT) {
            string key = sprintf("%s:%s", value.type(), value);
            if (seen{key}) {
                continue;
            }
            seen{key} = True;
        } else {
            if (any $1 === value, other) {
                continue;
            }
            push other, value;
        }
        push result, value;
    }
    return result;
}

#! Maximum number of sort keys accepted by @ref DP_FUNC_SORT_BY
const DpSortByMaxKeys = 32;

#! Stably sorts original hash records on one or more literal keys, placing missing and NULL values last in either direction
list<auto> sub dp_list_sort_by(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    auto keys_arg = dp_eval_arg(rec, exp, 1, tc);
    if (keys_arg.typeCode() != NT_LIST || !keys_arg.size()) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by expects a non-empty list of sort keys, got %s",
            keys_arg.fullType());
    }
    if (keys_arg.size() > DpSortByMaxKeys) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by accepts at most %d sort keys, got %d",
            DpSortByMaxKeys, keys_arg.size());
    }
    list<hash<auto>> key_specs = ();
    foreach auto spec in (keys_arg) {
        string field;
        auto direction = "asc";
        if (spec.typeCode() == NT_STRING) {
            field = spec;
        } else if (spec.typeCode() == NT_HASH) {
            foreach string hk in (keys spec) {
                if (hk != "field" && hk != "direction") {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key specification has unknown option %y "
                        "(allowed: 'field', 'direction')", hk);
                }
            }
            if (spec.field.typeCode() != NT_STRING) {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key 'field' must be a string, got %s",
                    spec.field.fullType());
            }
            field = spec.field;
            if (exists spec.direction) {
                direction = spec.direction;
            }
        } else {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key specification must be a string or hash, "
                "got %s", spec.fullType());
        }
        if (!field.val()) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", "sort_by key field path cannot be empty";
        }
        if (direction !== "asc" && direction !== "desc") {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key %y direction must be asc or desc, got %y (%s)",
                field, direction, direction.fullType());
        }
        push key_specs, {
            "label": field,
            "path": dp_find_in_location(field),
            "desc": direction == "desc",
        };
    }
    if (!source.size()) {
        return ();
    }
    int num_keys = key_specs.size();
    list<int> common_types = map NT_NOTHING, xrange(num_keys);
    list<*string> first_type_names = map NOTHING, xrange(num_keys);
    list<hash<auto>> keyed = ();
    foreach auto item in (source) {
        if (item.typeCode() != NT_HASH) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by expects a list of hash records, got %s",
                item.fullType());
        }
        list<auto> vals = ();
        for (int k = 0; k < num_keys; ++k) {
            auto val = dp_find_in_value(item, key_specs[k].path);
            if (!exists val || val === NULL) {
                push vals, NOTHING;
                continue;
            }
            int kind = val.typeCode();
            int common = common_types[k];
            if (inlist(kind, (NT_INT, NT_FLOAT, NT_NUMBER)) && common != NT_DATE && common != NT_STRING) {
                common_types[k] = common == NT_NUMBER || kind == NT_NUMBER ? NT_NUMBER
                    : common == NT_FLOAT || kind == NT_FLOAT ? NT_FLOAT : NT_INT;
            } else if ((kind == NT_DATE || kind == NT_STRING) && (common == NT_NOTHING || common == kind)) {
                common_types[k] = kind;
            } else if (exists first_type_names[k]) {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key %y has incompatible value types: %s "
                    "and %s", key_specs[k].label, first_type_names[k], val.fullType());
            } else {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort_by key %y expects numeric, date, or string "
                    "values, got %s", key_specs[k].label, val.fullType());
            }
            if (!exists first_type_names[k]) {
                first_type_names[k] = val.fullType();
            }
            push vals, val;
        }
        push keyed, {"vals": vals, "item": item};
    }
    auto sorted = sort_stable(keyed, int sub (hash<auto> a, hash<auto> b) {
        for (int k = 0; k < num_keys; ++k) {
            int cmp = DataProviderQueryEvaluator::compareForSort(a.vals[k], b.vals[k], key_specs[k].desc);
            if (cmp != 0) {
                return cmp;
            }
        }
        return 0;
    });
    return map $1.item, sorted;
}

#! Stably sorts original elements on their projected keys and retains unkeyed elements at the end
list<auto> sub dp_list_sort(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    list<hash<auto>> path = dp_list_path(exp.exp, dp_eval_arg(rec, exp, 1, tc));
    auto direction = dp_eval_arg(rec, exp, 2, tc) ?? "asc";
    if (direction !== "asc" && direction !== "desc") {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("sort direction must be asc or desc, got %y (%s)",
            direction, direction.fullType());
    }
    list<hash<auto>> keyed = ();
    list<auto> missing = ();
    int common = NT_NOTHING;
    foreach auto item in (source) {
        auto key = dp_find_in_value(item, path);
        if (!exists key || key === NULL) {
            push missing, item;
            continue;
        }
        common = dp_list_value_type(exp.exp, common, key, False);
        push keyed, {"key": key, "item": item};
    }
    for (int i = 0; i < keyed.size(); ++i) {
        keyed[i].key = dp_list_promote(keyed[i].key, common);
    }
    int sign = direction == "asc" ? 1 : -1;
    auto sorted = sort_stable(keyed, int sub (hash<auto> a, hash<auto> b) {
        return sign * (a.key <=> b.key);
    });
    list<auto> result = map $1.item, sorted;
    return result + missing;
}

#! Groups original elements in source order under string or integer keys
hash<auto> sub dp_list_group(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    auto location = dp_eval_arg(rec, exp, 1, tc);
    if (location.typeCode() != NT_STRING) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("group_by expects a string field path, got %s",
            location.fullType());
    }
    list<hash<auto>> path = dp_find_in_location(location);
    hash<string, list<auto>> groups = {};
    foreach auto item in (source) {
        auto key = dp_find_in_value(item, path);
        if (!exists key || key === NULL) {
            continue;
        }
        if (key.typeCode() != NT_STRING && key.typeCode() != NT_INT) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("group_by expects string or integer keys, got %s",
                key.fullType());
        }
        push groups{key.toString()}, item;
    }
    return groups;
}

#! Counts matches in the predicate's item context
int sub dp_count_if(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    list<auto> source = dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc));
    int matches = 0;
    foreach auto item in (source) {
        if (AbstractDataProvider::evalGenericExpressionValue(dp_stream_list_record(item), exp.args[1],
                dp_item_context(tc, item, $#, source.size())).toBool()) {
            ++matches;
        }
    }
    return matches;
}

#! Returns the string to parse for a strict parse expression, or @ref nothing if the value is absent
/** @param name the name of the expression, for error messages
    @param val the value to parse
    @param what what the expression parses, for error messages (ex: \c "an integer")

    @return the string, or @ref nothing if \a val is @ref nothing or @ref NULL

    @throw DATA-PROVIDER-EXPRESSION-ERROR \a val is not a string, or is a string that is not valid in its encoding

    @since DataProvider 3.17
*/
*string sub dp_strict_parse_string(string name, auto val, string what) {
    switch (val.typeCode()) {
        case NT_NOTHING:
        case NT_NULL:
            return;
        case NT_STRING:
            if (!val.isEncodingValid()) {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a string that gives %s; got a string "
                    "that is not valid in its encoding", name, what);
            }
            return val;
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a string that gives %s; got %s", name, what,
        AbstractDataProvider::getErrorValueDesc(val.type(), val));
}

#! Parses an integer strictly (@ref DP_FUNC_PARSE_INT)
/** The text must be an optional sign followed by decimal digits, with nothing before or after it (no space, no line
    break), in the range of a 64-bit integer; an integer is returned as it is; an absent value gives @ref nothing

    @throw DATA-PROVIDER-EXPRESSION-ERROR the value is not an integer, not a string, or is text that is not an integer

    @since DataProvider 3.17
*/
*int sub dp_parse_int(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto val = dp_eval_arg(rec, exp, 0, tc);
    if (val.typeCode() == NT_INT) {
        return val;
    }
    *string str = dp_strict_parse_string(exp.exp, val, "an integer");
    if (!exists str) {
        return;
    }
    # "\z" and not "$", which also matches before a line break at the end
    if (str !~ /^[-+]?[0-9]+\z/) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s is not an integer: the text must be an optional "
            "sign and decimal digits only", exp.exp, AbstractDataProvider::getErrorValueDesc("string", str));
    }
    number n = number(str);
    if (n > MAXINT || n < MININT) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s is outside the range of an integer (%d to %d)",
            exp.exp, AbstractDataProvider::getErrorValueDesc("string", str), MININT, MAXINT);
    }
    return n.toInt();
}

#! Parses a number strictly with a scale (@ref DP_FUNC_PARSE_NUMBER)
/** The text must be an optional sign, decimal digits and optionally a point and decimal digits, with nothing before
    or after it (no space, no line break, no exponent, no thousands separator); it can have at most \c scale decimal
    places: more are an error and are never rounded.  An integer is returned as a number; an absent value gives
    @ref nothing.  The scale must be an integer value of zero or more; it is not converted from another type.

    @throw DATA-PROVIDER-EXPRESSION-ERROR the scale is not an integer or is negative; the value is not a string or an
    integer, or is text that is not a number or that has more decimal places than the scale

    @since DataProvider 3.17
*/
*number sub dp_parse_number(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    auto scale = dp_eval_arg(rec, exp, 1, tc);
    if (scale.typeCode() != NT_INT) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects an integer scale (the number of decimal places "
            "allowed); got %s", exp.exp, AbstractDataProvider::getErrorValueDesc(scale.type(), scale));
    }
    if (scale < 0) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a scale of zero or more decimal places; got %d",
            exp.exp, scale);
    }
    auto val = dp_eval_arg(rec, exp, 0, tc);
    if (val.typeCode() == NT_INT) {
        return number(val);
    }
    *string str = dp_strict_parse_string(exp.exp, val, "a number");
    if (!exists str) {
        return;
    }
    # "\z" and not "$", which also matches before a line break at the end
    if (str !~ /^[-+]?[0-9]+(\.[0-9]+)?\z/) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s is not a number: the text must be an optional "
            "sign, decimal digits and optionally a point and decimal digits only", exp.exp,
            AbstractDataProvider::getErrorValueDesc("string", str));
    }
    int point = str.find(".");
    int places = point < 0 ? 0 : str.length() - point - 1;
    if (places > scale) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s has %d decimal place%s, but the scale allows at most "
            "%d; the value is not rounded", exp.exp, AbstractDataProvider::getErrorValueDesc("string", str), places,
            places == 1 ? "" : "s", scale);
    }
    return number(str);
}

#! Returns the date that the first of a list of masks gives for a string, when it reads the whole string
/** A mask matches only if the date that it gives, formatted with the same mask, is the string exactly: a mask that
    reads only the start of the string, or that reads it with other case or other digits, does not match

    @param name the name of the expression, for error messages
    @param val the value to parse: a string, a date (returned as it is), or no value (giving @ref nothing)
    @param masks the masks, tried in their order

    @throw DATA-PROVIDER-EXPRESSION-ERROR \a masks is not a non-empty list of strings; the value is not a string or a
    date; no mask matches the whole string

    @since DataProvider 3.17
*/
*date sub dp_parse_date_masks(string name, auto val, auto masks) {
    if (masks.typeCode() != NT_LIST || !masks) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a non-empty list of date masks; got %s", name,
            AbstractDataProvider::getErrorValueDesc(masks.type(), masks));
    }
    foreach auto mask in (masks) {
        if (mask.typeCode() != NT_STRING || !mask.val()) {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: date mask %d must be a non-empty string; got %s",
                name, $# + 1, AbstractDataProvider::getErrorValueDesc(mask.type(), mask));
        }
    }
    if (val.typeCode() == NT_DATE) {
        return val;
    }
    *string str = dp_strict_parse_string(name, val, "a date");
    if (!exists str) {
        return;
    }
    foreach string mask in (masks) {
        date d;
        try {
            d = date(str, mask);
        } catch (hash<ExceptionInfo> ex) {
            continue;
        }
        # the mask must read the whole string, as it is
        if (format_date(mask, d) === str) {
            return d;
        }
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: no date mask matches the whole of %s; masks tried: %s",
        name, AbstractDataProvider::getErrorValueDesc("string", str), AbstractDataProvider::getErrorValue(masks));
}

#! Returns True if the value is absent or a string of only whitespace (@ref DP_FUNC_IS_BLANK)
/** Whitespace is any Unicode space or line break character (the Unicode classes of \c \\s and \c \\p{Z}); any other
    value, including \c 0, an empty list or an empty hash, is not blank

    @since DataProvider 3.17
*/
bool sub dp_is_blank(auto val) {
    switch (val.typeCode()) {
        case NT_NOTHING:
        case NT_NULL:
            return True;
        case NT_STRING:
            if (!val.isEncodingValid()) {
                # a string that is not valid in its encoding has characters that cannot be read: it is not blank
                return False;
            }
            # "\z" and not "$", which also matches before a line break at the end (the line break is whitespace too)
            return val =~ /^[\s\p{Z}]*\z/u;
    }
    return False;
}

#! The type names of @ref DP_FUNC_IS_TYPE and the type code of each
/** @since DataProvider 3.18
*/
const hash<string, int> DpIsTypeCodes = {
    "date": NT_DATE,
    "int": NT_INT,
    "number": NT_NUMBER,
    "float": NT_FLOAT,
    "string": NT_STRING,
    "bool": NT_BOOLEAN,
    "binary": NT_BINARY,
    "list": NT_LIST,
    "hash": NT_HASH,
};

#! Why an argument that an expression requires to be written as a literal is not accepted
/** @since DataProvider 3.18
*/
hashdecl DpLiteralArgIssue {
    #! The position of the argument, from 0, or -1 if the argument is missing
    int pos;

    #! What is wrong with the argument, as a sentence without its final period
    string msg;
}

#! Describes an argument that is not a literal value, for error messages
/** @param arg an argument of an expression: a nested expression, a field reference or a template reference

    @return a description such as <tt>the field reference \@fmt</tt>

    @since DataProvider 3.18
*/
string sub dp_describe_non_literal_arg(auto arg) {
    # a name that is not valid in its encoding cannot be formatted: it is described as such
    if (arg instanceof hash<DataProviderExpression>) {
        return sprintf("the result of the expression %s", AbstractDataProvider::getErrorName(arg.exp));
    }
    if (arg instanceof hash<DataProviderFieldReference>) {
        return arg.field.isEncodingValid()
            ? sprintf("the field reference @%s", arg.field)
            : "a field reference with a name that is not valid in its encoding";
    }
    if (arg instanceof hash<DataProviderTemplateReference>) {
        return arg.raw.isEncodingValid()
            ? sprintf("the template reference %s", arg.raw)
            : "a template reference that is not valid in its encoding";
    }
    return sprintf("a value of type %s", arg.fullType());
}

#! Returns the number of values that a format string takes with the rules of @ref Qore::sprintf() "sprintf()"
/** The conversions are found as
    @ref Qore::sprintf() "sprintf()" finds them: \c "%%" is a percent sign; a percent sign followed by
    flags (\c "-", \c "+", a space, \c "0"), a field width, a precision (\c "." and digits) and a conversion character
    that formats a value (\c s, \c w, \c p, \c d, \c o, \c x, \c X, \c a, \c A, \c e, \c E, \c f, \c F, \c g, \c G,
    \c n, \c N, \c y or \c Y) takes one value; a percent sign followed by anything else is output as it is

    @since DataProvider 3.18
*/
int sub dp_format_value_count(string fmt) {
    return dp_format_value_conversions(fmt).size();
}

#! Returns the conversions of a format string that take a value, with the rules of @ref Qore::sprintf() "sprintf()"
/** See @ref dp_format_value_count() for the rules

    @since DataProvider 3.18
*/
list<string> sub dp_format_value_conversions(string fmt) {
    list<string> rv = ();
    # a percent sign that starts no conversion matches alone, so the search continues after it, as sprintf() does
    foreach string conv in (fmt =~ x/(%(?:%|[-+ 0]*[0-9]*(?:\.[0-9]*)?[swpdoxXaAeEfFgGnNyY])?)/g) {
        if (conv != "%%" && conv != "%") {
            push rv, conv;
        }
    }
    return rv;
}

#! The largest field width and precision of a conversion of the format string of @ref DP_FUNC_FORMAT
/** A larger field width or precision is refused when the expression is validated, as the format string alone
    could then make output of any size: \c "%2000000000s" is a string of two billion characters, and the field width
    of \c %N is the indentation of every nested level of the value.  The output still grows with the values
    formatted, as with any conversion of a value to a string (the digits of a number with a large exponent with
    \c %f, the nesting of a value with \c %N)

    @since DataProvider 3.18
*/
const int DpFormatMaxField = 1024;

#! Returns the first conversion of a format string with a field width or a precision larger than DpFormatMaxField
/** @since DataProvider 3.18
*/
*string sub dp_format_oversized_conversion(string fmt) {
    foreach string conv in (dp_format_value_conversions(fmt)) {
        *list<*string> nums = (conv =~ x/^%[-+ 0]*([0-9]*)(?:\.([0-9]*))?/);
        foreach *string num in (nums) {
            # leading zeros are flags of the conversion, so the digits are compared without them
            string digits = num ?? "";
            digits =~ s/^0+//;
            if (digits.size() > 4 || (digits && digits.toInt() > DpFormatMaxField)) {
                return conv;
            }
        }
    }
}

#! Returns the name of the built-in expression with arguments that must be literals whose rules apply, or nothing
/** The rules of the arguments of @ref DP_FUNC_FORMAT "format" and @ref DP_FUNC_IS_TYPE "is_type" that must be
    written as literals are part of the contract of the built-in expressions, and apply to their built-in definitions,
    also to an unchanged copy of one under another name, which the built-in implementation evaluates with the same
    rules; an application or a data provider can define an expression with another contract, which has the rules of
    the arguments that its definition marks @ref DataProviderArgInfo::literal "literal"

    The definitions are compared as they are in the process, with their type objects: a definition that was converted
    to another form and back (such as one taken from a provider index) is not the built-in definition

    @param name the name of the expression
    @param info the definition of the expression where it is used, or @ref nothing if it is not known there, in which
    case the built-in expression of the name is the one evaluated

    @since DataProvider 3.18
*/
*string sub dp_builtin_literal_arg_name(string name, *hash<DataProviderExpressionInfo> info) {
    if (!info) {
        return (name == DP_FUNC_FORMAT || name == DP_FUNC_IS_TYPE) ? name : NOTHING;
    }
    # the built-in definitions mark their literal arguments
    if (!dp_definition_has_literal_args(info)) {
        return;
    }
    # compared strictly: equal values of the same types, which also compares strings that are not valid in their
    # encoding without an error
    foreach string builtin in ((DP_FUNC_FORMAT, DP_FUNC_IS_TYPE)) {
        if (info === ExtendedExpressionImplementations{builtin}.exp) {
            return builtin;
        }
    }
}

#! An argument of an expression that does not follow the rules of the arguments written as literals
/** Returned by @ref DataProvider::AbstractDataProvider::getLiteralArgIssues() "AbstractDataProvider::getLiteralArgIssues()"

    @since DataProvider 3.18
*/
public hashdecl DataProviderArgIssue {
    #! The position of the argument, from 0, or -1 for the number of arguments
    int pos;

    #! A stable code for the issue
    /** - \c ARG-COUNT: the built-in @ref DP_FUNC_FORMAT "format" (or an unchanged copy of its definition) has no
          format string, or the built-in @ref DP_FUNC_IS_TYPE "is_type" (or a copy) does not have two arguments
        - \c NOT-LITERAL: an argument that must be written as a literal is not known before the expression is
          expanded, or is a field reference, a template reference or an expression
        - \c NOT-STRING: an argument that must be a string literal is a literal of another type: the format string
          of the built-in format, the type name of the built-in is_type, or an argument marked literal whose
          signature is a string type that does not accept the literal
        - \c ENCODING: a string literal that is not valid in its encoding
        - \c NOT-ALLOWED: a literal that is not one of the allowed values of the argument
        - \c FORMAT-VALUE-COUNT: the format string of the built-in format takes another number of values than are
          given
        - \c FORMAT-FIELD-LIMIT: a conversion of the format string of the built-in format has a field width or
          precision larger than 1024
    */
    string code;

    #! The issue in English
    string msg;
}

#! Returns True if an argument of an expression must be written as a literal
/** @param builtin_name the name of the built-in expression whose rules apply, or @ref nothing if the definition's
    own rules apply
    @param info the definition of the expression if its own rules apply
    @param pos the position of the argument

    @since DataProvider 3.18
*/
bool sub dp_arg_is_literal(*string builtin_name, *hash<DataProviderExpressionInfo> info, int pos) {
    switch (builtin_name) {
        case DP_FUNC_FORMAT: return pos == 0;
        case DP_FUNC_IS_TYPE: return pos == 1;
    }
    return dp_arg_info(info, pos).literal ?? False;
}

#! Returns the argument information of an argument of an expression; the last describes the rest for varargs
/** @since DataProvider 3.18
*/
*hash<DataProviderArgInfo> sub dp_arg_info(*hash<DataProviderExpressionInfo> info, int pos) {
    if (!info.arg_info) {
        return;
    }
    int size = info.arg_info.lsize();
    if (pos < size) {
        return info.arg_info[pos];
    }
    # the last describes the varargs tail when it describes the last argument of the signature
    if (info.varargs && size >= (info.args.lsize() ?: size)) {
        return info.arg_info[size - 1];
    }
}

#! Returns True if the signature of an argument of a definition takes only string values
/** The signature of the last argument describes the rest for varargs

    @since DataProvider 3.18
*/
bool sub dp_signature_takes_only_strings(*hash<DataProviderExpressionInfo> info, int pos) {
    if (!info.args) {
        return False;
    }
    *hash<DataProviderSignatureTypeInfo> sig = info.args[pos];
    if (!sig) {
        if (!info.varargs) {
            return False;
        }
        sig = info.args.last();
    }
    return sig.type_code == ST_Value && sig.type && sig.type.getBaseTypeCode() == NT_STRING;
}

#! Returns True if the signature of an argument of a definition is a string type that does not accept a literal
/** @since DataProvider 3.18
*/
bool sub dp_signature_refuses_non_string(*hash<DataProviderExpressionInfo> info, int pos, auto arg) {
    if (!dp_signature_takes_only_strings(info, pos)) {
        return False;
    }
    hash<DataProviderSignatureTypeInfo> sig = info.args[pos] ?? info.args.last();
    return !sig.type.isAssignableFrom(Priv::get_value_type(arg));
}

#! Returns True if a definition has an argument that must be written as a literal
/** @since DataProvider 3.18
*/
bool sub dp_definition_has_literal_args(*hash<DataProviderExpressionInfo> info) {
    foreach hash<DataProviderArgInfo> ai in (info.arg_info) {
        if (ai.literal) {
            return True;
        }
    }
    return False;
}

#! Returns True if an argument is not a literal: an expression, a field reference or a template reference
/** @since DataProvider 3.18
*/
bool sub dp_arg_is_reference_or_expression(auto arg) {
    return arg instanceof hash<DataProviderExpression> || arg instanceof hash<DataProviderFieldReference>
        || arg instanceof hash<DataProviderTemplateReference>;
}

#! Returns every argument of an expression that does not follow the rules of the arguments written as literals
/** The core of @ref DataProvider::AbstractDataProvider::getLiteralArgIssues()
    "AbstractDataProvider::getLiteralArgIssues()" and of the checks when DPQL is parsed and serialized, by
    @ref AbstractDataProvider::verifyGenericExpression() "AbstractDataProvider::verifyGenericExpression()" and
    @ref AbstractDataProvider::verifyExpression() "AbstractDataProvider::verifyExpression()", and when the built-in
    expressions are evaluated.

    The rules of the built-in expressions apply when \a info is the built-in definition of one of them, under any
    name, or is @ref nothing and \a name is the name of one (the built-in expression is the one evaluated then):
    - @ref DP_FUNC_FORMAT "format": the format string is a string literal, has no field width or precision above
      @ref DpFormatMaxField, and takes as many values as are given
    - @ref DP_FUNC_IS_TYPE "is_type": two arguments, and the type name is a string literal and one of the type names

    Any other definition has its own rules: an argument whose @ref DataProviderArgInfo::literal "literal" is
    @ref True must be a literal that is known before the expression is expanded, a string if the type of its
    signature is a string type that does not accept the literal, valid in its encoding if it is a string, and one of
    its allowed values if it has allowed values and does not accept others.

    @param name the name of the expression as it is written; the messages of the rules of a definition use it (those
    of the built-in rules name the built-in expression)
    @param info the definition of the expression, or @ref nothing for the built-in expression of \a name
    @param args the arguments as they are written, before any template is expanded
    @param dynamic for each argument, @ref True if it is not known before the expression is expanded; the same size
    as \a args

    @return the issues, at most one for each argument, in the order of the arguments; an issue with the number of
    arguments (position -1) is the only issue returned

    @since DataProvider 3.18
*/
list<hash<DataProviderArgIssue>> sub dp_literal_arg_issues(string name, *hash<DataProviderExpressionInfo> info,
        list<auto> args, list<bool> dynamic) {
    @assert(dynamic.size() == args.size());
    *string builtin_name = dp_builtin_literal_arg_name(name, info);
    if (!builtin_name && !dp_definition_has_literal_args(info)) {
        return ();
    }
    list<hash<DataProviderArgIssue>> rv = ();
    switch (builtin_name) {
        case DP_FUNC_FORMAT: {
            if (!args) {
                return (<DataProviderArgIssue>{
                    "pos": -1,
                    "code": "ARG-COUNT",
                    "msg": "format requires a format string written as a string literal, such as \"%s: %y\"",
                },);
            }
            break;
        }

        case DP_FUNC_IS_TYPE: {
            if (args.size() != 2) {
                # also checked with the signature, which an expression that is evaluated without being validated
                # has not been: a missing type name would compare the type of the value with no type
                return (<DataProviderArgIssue>{
                    "pos": -1,
                    "code": "ARG-COUNT",
                    "msg": sprintf("is_type requires a value and a type name written as a string literal, such as "
                        "is_type(@value, \"date\"); got %d argument%s", args.size(), args.size() == 1 ? "" : "s"),
                },);
            }
            break;
        }
    }

    foreach auto arg in (args) {
        int pos = $#;
        if (!dp_arg_is_literal(builtin_name, info, pos)) {
            continue;
        }
        if (*hash<DataProviderArgIssue> issue = dp_literal_arg_pos_issue(name, builtin_name, info, args, pos,
                dynamic[pos])) {
            push rv, issue;
        }
    }
    return rv;
}

#! Returns the issue of one argument that must be written as a literal, or nothing
/** @since DataProvider 3.18
*/
*hash<DataProviderArgIssue> sub dp_literal_arg_pos_issue(string name, *string builtin_name,
        *hash<DataProviderExpressionInfo> info, list<auto> args, int pos, bool dynamic) {
    auto arg = args[pos];
    string desc = dynamic
        ? "a value that is known only when the expression is expanded"
        : dp_describe_non_literal_arg(arg);
    bool non_literal = dynamic || dp_arg_is_reference_or_expression(arg);
    switch (builtin_name) {
        case DP_FUNC_FORMAT: {
            if (non_literal || arg.typeCode() != NT_STRING) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": non_literal ? "NOT-LITERAL" : "NOT-STRING",
                    "msg": sprintf("the format string of format must be written as a string literal, such as "
                        "\"%%s: %%y\"; it is %s, and a format string is never taken from data or from another "
                        "expression", desc),
                };
            }
            if (!arg.isEncodingValid()) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": "ENCODING",
                    "msg": "the format string of format is not valid in its encoding",
                };
            }
            if (*string conv = dp_format_oversized_conversion(arg)) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": "FORMAT-FIELD-LIMIT",
                    "msg": sprintf("the conversion %y of the format string of format has a field width or precision "
                        "larger than %d", conv, DpFormatMaxField),
                };
            }
            int takes = dp_format_value_count(arg);
            int given = args.size() - 1;
            if (takes != given) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": "FORMAT-VALUE-COUNT",
                    "msg": sprintf("the format string %y of format takes %d value%s, but %d %s given", arg, takes,
                        takes == 1 ? "" : "s", given, given == 1 ? "is" : "are"),
                };
            }
            return;
        }

        case DP_FUNC_IS_TYPE: {
            if (non_literal || arg.typeCode() != NT_STRING) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": non_literal ? "NOT-LITERAL" : "NOT-STRING",
                    "msg": sprintf("the type name of is_type must be written as a string literal, such as \"date\"; "
                        "it is %s", desc),
                };
            }
            if (!arg.isEncodingValid()) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": "ENCODING",
                    "msg": "the type name of is_type is not valid in its encoding",
                };
            }
            if (!DpIsTypeCodes{arg}) {
                return <DataProviderArgIssue>{
                    "pos": pos,
                    "code": "NOT-ALLOWED",
                    "msg": sprintf("%s is not a type name of is_type; the type names are: %s",
                        AbstractDataProvider::getErrorValueDesc("string", arg), join(", ", keys DpIsTypeCodes)),
                };
            }
            return;
        }
    }

    # the rules of the definition
    *hash<DataProviderArgInfo> ai = dp_arg_info(info, pos);
    # the strings of the definition are described so that one that is not valid in its encoding is no error
    string arg_desc = sprintf("argument %d%s of %s", pos + 1,
        ai.display_name ? sprintf(" (%s)", ai.display_name.isEncodingValid()
            ? ai.display_name
            : "a name that is not valid in its encoding") : "",
        AbstractDataProvider::isEncodingInvalid(name) ? "an expression with a name that is not valid in its encoding"
            : name);
    if (non_literal) {
        return <DataProviderArgIssue>{
            "pos": pos,
            "code": "NOT-LITERAL",
            "msg": sprintf("%s must be written as a literal; it is %s", arg_desc, desc),
        };
    }
    if (arg.typeCode() != NT_STRING) {
        if (dp_signature_refuses_non_string(info, pos, arg)) {
            return <DataProviderArgIssue>{
                "pos": pos,
                "code": "NOT-STRING",
                "msg": sprintf("%s must be written as a string literal; it is %s", arg_desc, desc),
            };
        }
    } else if (!arg.isEncodingValid()) {
        return <DataProviderArgIssue>{
            "pos": pos,
            "code": "ENCODING",
            "msg": sprintf("%s is not valid in its encoding", arg_desc),
        };
    }
    if (ai.allowed_values && !ai.allowed_values_creatable) {
        foreach hash<Util::AllowedValueInfo> av in (ai.allowed_values) {
            if (av.value === arg) {
                return;
            }
        }
        return <DataProviderArgIssue>{
            "pos": pos,
            "code": "NOT-ALLOWED",
            "msg": sprintf("%s is %s, which is not one of its allowed values: %s", arg_desc,
                AbstractDataProvider::getErrorValueDesc(arg.type(), arg),
                (foldl $1 + ", " + $2, (map AbstractDataProvider::getErrorValue($1.value), ai.allowed_values))),
        };
    }
}

#! Returns why an argument that the expression requires to be written as a literal is not accepted, or nothing
/** The first issue of @ref dp_literal_arg_issues() for the built-in expression of the name, with arguments that
    are all known (none is expanded later)

    This is checked when DPQL is parsed and serialized, by
    @ref AbstractDataProvider::verifyGenericExpression() "AbstractDataProvider::verifyGenericExpression()" and
    @ref AbstractDataProvider::verifyExpression() "AbstractDataProvider::verifyExpression()", and again when the
    expression is evaluated, so an expression that was never validated is refused too.

    @param exp the expression
    @param name the name of the expression whose rules are checked; by default the name of \a exp; an
    implementation gives its own name, so that it checks its own rules under any name that it is registered with

    @return why an argument is not accepted, or @ref nothing if the arguments are accepted or the expression has no
    literal arguments

    @since DataProvider 3.18
*/
*hash<DpLiteralArgIssue> sub dp_literal_arg_issue(hash<DataProviderExpression> exp, *string name) {
    string n = name ?? exp.exp;
    if (n != DP_FUNC_FORMAT && n != DP_FUNC_IS_TYPE) {
        return;
    }
    return dp_definition_literal_arg_issue(n, NOTHING, exp.args);
}

#! Returns the first argument that does not follow the literal rules of a definition, or nothing
/** @param name the name of the expression
    @param info the definition where the expression is used, or @ref nothing if it is not known there, in which case
    the built-in expression of the name is the one evaluated
    @param args the arguments

    @since DataProvider 3.18
*/
*hash<DpLiteralArgIssue> sub dp_definition_literal_arg_issue(string name, *hash<DataProviderExpressionInfo> info,
        *softlist<auto> args) {
    # a definition without arguments marked literal has no literal rules, and is no built-in definition
    if (info && !dp_definition_has_literal_args(info)) {
        return;
    }
    list<auto> arg_list = args ?? ();
    list<bool> dynamic = map False, arg_list;
    list<hash<DataProviderArgIssue>> issues = dp_literal_arg_issues(name, info, arg_list, dynamic);
    if (issues) {
        return <DpLiteralArgIssue>{
            "pos": issues[0].pos,
            "msg": issues[0].msg,
        };
    }
}

#! Raises an error if an expression that is evaluated does not have the number of arguments that it takes
/** An expression is evaluated without being validated with
    @ref AbstractDataProvider::verifyGenericExpression() "AbstractDataProvider::verifyGenericExpression()" when it is
    given directly to @ref AbstractDataProvider::evalGenericExpression() "AbstractDataProvider::evalGenericExpression()"

    @throw DATA-PROVIDER-EXPRESSION-ERROR the expression does not have \a count arguments

    @since DataProvider 3.18
*/
sub dp_check_arg_count(hash<DataProviderExpression> exp, int count) {
    if (exp.args.lsize() != count) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("expression %y requires %d argument%s; got %d", exp.exp, count,
            count == 1 ? "" : "s", exp.args.lsize());
    }
}

#! Raises an error if an argument that an expression requires to be written as a literal is not accepted
/** @throw DATA-PROVIDER-EXPRESSION-ERROR an argument is not accepted; see @ref dp_literal_arg_issue()

    @since DataProvider 3.18
*/
sub dp_check_literal_args(hash<DataProviderExpression> exp, *string name) {
    if (*hash<DpLiteralArgIssue> issue = dp_literal_arg_issue(exp, name)) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", issue.msg;
    }
}

#! Returns True if a value has the type named by the literal type name of the expression (@ref DP_FUNC_IS_TYPE)
/** @throw DATA-PROVIDER-EXPRESSION-ERROR the type name is not a string literal or not a type name of the expression

    @since DataProvider 3.18
*/
bool sub dp_is_type(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    # its own rules, also when it is registered under another name
    dp_check_literal_args(exp, DP_FUNC_IS_TYPE);
    return dp_eval_arg(rec, exp, 0, tc).typeCode() == DpIsTypeCodes{exp.args[1]};
}

#! Returns a duration as an integer number of milliseconds (@ref DP_FUNC_DURATION_MS)
/** The value must be a relative date (a duration) without years or months, which have no fixed length; a part of a
    millisecond is truncated toward zero, as with
    @ref Qore::get_duration_milliseconds() "get_duration_milliseconds()"; no value gives @ref nothing

    @throw DATA-PROVIDER-EXPRESSION-ERROR the value is not a date, is an absolute date, has years or months, or is
    outside the range of an integer in milliseconds

    @since DataProvider 3.18
*/
*int sub dp_duration_ms(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    dp_check_arg_count(exp, 1);
    auto val = dp_eval_arg(rec, exp, 0, tc);
    switch (val.typeCode()) {
        case NT_NOTHING:
        case NT_NULL:
            return;
        case NT_DATE:
            break;
        default:
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a duration (a relative date, such as "
                "PT1H30M); got %s", exp.exp, AbstractDataProvider::getErrorValueDesc(val.type(), val));
    }
    if (val.absolute()) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s expects a duration (a relative date, such as PT1H30M); "
            "got the absolute date %y", exp.exp, val);
    }
    hash<auto> info = date_info(val);
    if (info.year || info.month) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: the duration %y has years or months, which have no "
            "fixed length in milliseconds", exp.exp, val);
    }
    number us = ((((number(info.day) * 24 + info.hour) * 60 + info.minute) * 60 + info.second) * 1000000)
        + info.microsecond;
    # truncated toward zero
    number ms = us / 1000n;
    # relative dates are limited to 2^31 hours, which fit; checked in case the limits of dates change
    if (ms > MAXINT || ms < MININT) {
        throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: the duration %y is outside the range of an integer in "
            "milliseconds", exp.exp, val);
    }
    return ms.toInt();
}

#! Parses a boolean strictly (@ref DP_FUNC_PARSE_BOOL)
/** The text must be \c true or \c false in any case of ASCII letters (\c TRUE, \c False), or \c 1 or \c 0, with
    nothing before or after it; a boolean is returned as it is; no value gives @ref nothing

    @throw DATA-PROVIDER-EXPRESSION-ERROR the value is not a boolean, not a string, or is any other text

    @since DataProvider 3.18
*/
*bool sub dp_parse_bool(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    dp_check_arg_count(exp, 1);
    auto val = dp_eval_arg(rec, exp, 0, tc);
    if (val.typeCode() == NT_BOOLEAN) {
        return val;
    }
    *string str = dp_strict_parse_string(exp.exp, val, "a boolean");
    if (!exists str) {
        return;
    }
    # ASCII letters only, so that no other character can be read as one of them; "\z" and not "$", which also
    # matches before a line break at the end
    if (str =~ /^(?:[Tt][Rr][Uu][Ee]|1)\z/) {
        return True;
    }
    if (str =~ /^(?:[Ff][Aa][Ll][Ss][Ee]|0)\z/) {
        return False;
    }
    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s is not a boolean: the text must be true, false (in any "
        "case), 1 or 0", exp.exp, AbstractDataProvider::getErrorValueDesc("string", str));
}

#! Formats values with the literal format string of the expression (@ref DP_FUNC_FORMAT)
/** The values are formatted with @ref Qore::vsprintf() "vsprintf()", so the result is the
    same as that of @ref Qore::sprintf() "sprintf()" with the same
    format string and values

    @throw DATA-PROVIDER-EXPRESSION-ERROR the format string is not a string literal, has a conversion with a field
    width or precision larger than DpFormatMaxField, or takes another number of values than are given; a value
    cannot be formatted (a \c SPRINTF-ERROR or an \c ENCODING-CONVERSION-ERROR of
    @ref Qore::vsprintf() "vsprintf()", such as for a
    value with characters that the encoding of the format string does not have)

    @since DataProvider 3.18
*/
string sub dp_format(hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
    # its own rules, also when it is registered under another name
    dp_check_literal_args(exp, DP_FUNC_FORMAT);
    list<auto> vals = ();
    for (int i = 1; i < exp.args.lsize(); ++i) {
        push vals, dp_eval_arg(rec, exp, i, tc);
    }
    try {
        return vsprintf(exp.args[0], vals);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "SPRINTF-ERROR" || ex.err == "ENCODING-CONVERSION-ERROR") {
            throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s: %s", exp.exp, ex.desc);
        }
        rethrow;
    }
}

#! The signature type of a list of strings, such as the date masks of @ref DP_FUNC_PARSE_DATE
/** @since DataProvider 3.17
*/
const DpStringListSignatureType = <DataProviderSignatureTypeInfo>{
    "type": new ListDataType("list<string>", StringType),
    "type_code": ST_Any,
};

#! The signature type of the mask of @ref DP_OP_TO_DATE, one mask or a list of masks
/** @since DataProvider 3.17 a list of masks
*/
const DpDateMaskSignatureType = <DataProviderSignatureTypeInfo>{
    "type": new QoreUnionDataType((AbstractDataProviderTypeMap."*string", new ListDataType("list<string>", StringType))),
    "type_code": ST_Any,
};

#! Argument information for reducers accepting an optional path into each record
const DpListPathArgs = (
    <DataProviderArgInfo>{
        "display_name": "List",
        "short_desc": "List of values or records",
        "desc": "The values or records to process",
    },
    <DataProviderArgInfo>{
        "display_name": "Field path",
        "short_desc": "Optional path into each record",
        "desc": "A field path such as amount or invoice.amount",
    },
);

#! Extended expression implementations for data providers
/** @since DataProvider 3.3
*/
public const hash<auto> ExtendedExpressionImplementations = {
    DP_FUNC_SUM: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_SUM,
            "display_name": "sum",
            "short_desc": "Returns the sum of numeric list elements",
            "desc": "Returns the sum of numeric list elements, optionally at a field path. Missing and null values are skipped. "
                "An empty input gives an integer zero.",
            "symbol": "sum()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": new QoreUnionDataType(("int", "float", "number")),
        },
        "impl": \dp_list_reduce(),
    },
    DP_FUNC_AVG: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_AVG,
            "display_name": "avg",
            "short_desc": "Returns the arithmetic mean of numeric list elements",
            "desc": "Returns the arithmetic mean of numeric list elements, optionally at a field path. Missing and null values are skipped. "
                "An empty input gives NOTHING.",
            "symbol": "avg()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": new QoreUnionDataType(("*int", "float", "number")),
        },
        "impl": \dp_list_reduce(),
    },
    DP_FUNC_MIN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MIN,
            "display_name": "min",
            "short_desc": "Returns the smallest numeric, date, or string list element",
            "desc": "Returns the smallest numeric, date, or string list element, optionally at a field path. Missing and null values are skipped. "
                "An empty input gives NOTHING.",
            "symbol": "min()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": new QoreUnionDataType(("*int", "float", "number", "date", "string")),
        },
        "impl": \dp_list_reduce(),
    },
    DP_FUNC_MAX: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MAX,
            "display_name": "max",
            "short_desc": "Returns the largest numeric, date, or string list element",
            "desc": "Returns the largest numeric, date, or string list element, optionally at a field path. Missing and null values are skipped. "
                "An empty input gives NOTHING.",
            "symbol": "max()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": new QoreUnionDataType(("*int", "float", "number", "date", "string")),
        },
        "impl": \dp_list_reduce(),
    },
    DP_FUNC_COUNT_IF: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_COUNT_IF,
            "display_name": "count_if",
            "short_desc": "Counts list elements satisfying an item-scoped predicate",
            "desc": "Counts list elements satisfying an item-scoped predicate",
            "symbol": "count_if()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureAnyType),
            "arg_info": (DpListPathArgs[0], <DataProviderArgInfo>{"display_name": "Predicate",
                "short_desc": "Condition to count", "desc": "Evaluated against each list element"},),
            "min_args": 2,
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": \dp_count_if(),
    },
    DP_FUNC_DISTINCT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_DISTINCT,
            "display_name": "distinct",
            "short_desc": "Returns the first occurrence of each distinct projected value",
            "desc": "Returns the first occurrence of each distinct projected value",
            "symbol": "distinct()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": \dp_list_distinct(),
    },
    DP_FUNC_SORT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_SORT,
            "display_name": "sort",
            "short_desc": "Stably sorts values or records by an optional field path",
            "desc": "Stably sorts values or records by an optional field path",
            "symbol": "sort()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType,
                DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs + (<DataProviderArgInfo>{"display_name": "Order",
                "short_desc": "Sort direction", "desc": "Use asc (default) or desc"},),
            "return_type_first_arg": True,
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": \dp_list_sort(),
    },
    DP_FUNC_SORT_BY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_SORT_BY,
            "display_name": "sort_by",
            "short_desc": "Stably sorts records by one or more literal keys",
            "desc": "Stably sorts a list of hash records by one or more literal keys (at most 32), each given as a "
                "field path string (ascending) or a hash with 'field' and optional 'direction' ('asc' or 'desc'). "
                "Missing and NULL values sort last in either direction. Values under each key must be all numeric, "
                "all dates, or all strings; mixed int, float, and number values are compared by exact numeric value, "
                "and NaN values sort equal to each other after all other numbers (before NULL in ascending order, "
                "first in descending order).",
            "symbol": "sort_by()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureListType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Records",
                    "short_desc": "List of records to sort",
                    "desc": "A list of hash records to sort stably",
                },
                <DataProviderArgInfo>{
                    "display_name": "Keys",
                    "short_desc": "Sort key specifications",
                    "desc": "A non-empty list of up to 32 literal sort keys, each a field path string (ascending) "
                        "or a hash with 'field' and optional 'direction' ('asc' or 'desc')",
                },
            ),
            "return_type_first_arg": True,
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": \dp_list_sort_by(),
    },
    DP_FUNC_GROUP_BY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GROUP_BY,
            "display_name": "group_by",
            "short_desc": "Groups the original list elements by a field path",
            "desc": "Groups the original list elements by a field path",
            "symbol": "group_by()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureStringType),
            "arg_info": (DpListPathArgs[0], <DataProviderArgInfo>{"display_name": "Group key",
                "short_desc": "Path to the group key", "desc": "A path to a string or integer field"},),
            "return_type": AbstractDataProviderTypeMap."hash",
        },
        "impl": \dp_list_group(),
    },
    DP_FUNC_GREATEST: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GREATEST,
            "display_name": "greatest",
            "short_desc": "Returns the greatest of the supplied values",
            "desc": "Returns the greatest of the supplied values",
            "symbol": "greatest()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (<DataProviderArgInfo>{"display_name": "Value", "short_desc": "Value to compare",
                "desc": "A numeric value, date, or string"},),
            "varargs": True,
            "min_args": 1,
            "return_type": new QoreUnionDataType(("*int", "float", "number", "date", "string")),
        },
        "impl": \dp_scalar_extreme(),
    },
    DP_FUNC_LEAST: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_LEAST,
            "display_name": "least",
            "short_desc": "Returns the least of the supplied values",
            "desc": "Returns the least of the supplied values",
            "symbol": "least()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (<DataProviderArgInfo>{"display_name": "Value", "short_desc": "Value to compare",
                "desc": "A numeric value, date, or string"},),
            "varargs": True,
            "min_args": 1,
            "return_type": new QoreUnionDataType(("*int", "float", "number", "date", "string")),
        },
        "impl": \dp_scalar_extreme(),
    },
    DP_FUNC_MEDIAN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MEDIAN,
            "display_name": "median",
            "short_desc": "Returns the median of the numeric values in a list",
            "desc": "Returns the median of the numeric values in a list",
            "symbol": "median()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureOptionalStringType),
            "arg_info": DpListPathArgs,
            "return_type": new QoreUnionDataType(("*int", "float", "number")),
        },
        "impl": \dp_list_reduce(),
    },
    DP_FUNC_FLATTEN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_FLATTEN,
            "display_name": "flatten",
            "short_desc": "Expands lists by one level",
            "desc": "Keeps the elements of each nested list in source order. Other elements are kept as they are.",
            "symbol": "flatten()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType,),
            "arg_info": (DpListPathArgs[0],),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            list<auto> result = ();
            foreach auto item in (dp_list_source(exp.exp, dp_eval_arg(rec, exp, 0, tc))) {
                if (item.typeCode() == NT_LIST) {
                    result += item;
                } else {
                    push result, item;
                }
            }
            return result;
        },
    },
    DP_FUNC_MIN_BY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MIN_BY,
            "display_name": "min_by",
            "short_desc": "Returns the first element with the smallest key",
            "desc": "Skips missing and null keys. Returns NOTHING when no element has a key.",
            "symbol": "min_by()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureStringType),
            "arg_info": (DpListPathArgs[0], <DataProviderArgInfo>{"display_name": "Key path",
                "short_desc": "Field to compare", "desc": "Path to a numeric, date, or string key"}),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": \dp_list_extreme_by(),
    },
    DP_FUNC_MAX_BY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MAX_BY,
            "display_name": "max_by",
            "short_desc": "Returns the first element with the largest key",
            "desc": "Skips missing and null keys. Returns NOTHING when no element has a key.",
            "symbol": "max_by()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureStringType),
            "arg_info": (DpListPathArgs[0], <DataProviderArgInfo>{"display_name": "Key path",
                "short_desc": "Field to compare", "desc": "Path to a numeric, date, or string key"}),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": \dp_list_extreme_by(),
    },
    DP_FUNC_PERCENTILE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_PERCENTILE,
            "display_name": "percentile",
            "short_desc": "Returns a percentile of numeric values",
            "desc": "Linearly interpolates between adjacent ranks. Skips missing and null values.",
            "symbol": "percentile()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureNumberType,
                DataProviderSignatureOptionalStringType),
            "arg_info": (DpListPathArgs[0], <DataProviderArgInfo>{"display_name": "Percentage",
                "short_desc": "Percentile to compute", "desc": "A number from 0 to 100 inclusive"}, DpListPathArgs[1]),
            "return_type": new QoreUnionDataType(("*int", "float", "number")),
        },
        "impl": \dp_list_reduce(),
    },
    # --- Comparison extras ---
    DP_OP_ABSOLUTE_EQ: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_ABSOLUTE_EQ,
            "display_name": "absolute equals (===)",
            "short_desc": "Returns True if both type and value are equal",
            "desc": "Returns `True` if both arguments have the same type and the same value; no type "
                "conversions are performed",
            "symbol": "===",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to compare",
                    "desc": "A value to compare; types and values must be identical",
                    "label_after": "===",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to compare",
                    "desc": "A value to compare; types and values must be identical",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_absolute_eq(rec, exp, tc) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_absolute_eq(rec, exp, tc);
        },
    },
    DP_OP_ABSOLUTE_NE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_ABSOLUTE_NE,
            "display_name": "absolute not equals (!==)",
            "short_desc": "Returns True if type or value differ",
            "desc": "Returns `True` if the arguments differ in type or value; no type conversions are performed",
            "symbol": "!==",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to compare",
                    "desc": "A value to compare; expression returns True if types or values differ",
                    "label_after": "!==",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to compare",
                    "desc": "A value to compare; expression returns True if types or values differ",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_not3(dp_cond_absolute_eq(rec, exp, tc)) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_not3(dp_cond_absolute_eq(rec, exp, tc));
        },
    },
    DP_OP_RANGE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_RANGE,
            "display_name": "in range",
            "short_desc": "Returns True if the first argument is >= second and < third",
            "desc": "Returns `True` if the first argument is greater than or equal to the second and strictly "
                "less than the third",
            "symbol": "inRange",
            "render_template": "$arg[0] inRange $arg[1] and $arg[2]",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to compare",
                    "desc": "The value to compare",
                    "label_after": "in range of",
                },
                <DataProviderArgInfo>{
                    "display_name": "Lower bound",
                    "short_desc": "The lower bound (inclusive)",
                    "desc": "The lower bound; the value must be greater than or equal to this",
                    "label_after": "and",
                },
                <DataProviderArgInfo>{
                    "display_name": "Upper bound",
                    "short_desc": "The upper bound (exclusive)",
                    "desc": "The upper bound; the value must be strictly less than this",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_range(DP_SEARCH_OP_LT, rec, exp, tc) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_range(DP_SEARCH_OP_LT, rec, exp, tc);
        },
    },
    DP_OP_HAS_VALUE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_HAS_VALUE,
            "display_name": "has value",
            "short_desc": "True when the value counts as true (not 0, not empty)",
            "desc": "Returns `True` if the argument has a value that can be converted to boolean `True`",
            "symbol": "val",
            "render_template": "$arg[0].val()",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value to check",
                    "short_desc": "The value to check",
                    "desc": "The value to check as a boolean type",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).val();
        },
    },

    # --- Arithmetic ---
    DP_OP_PLUS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_PLUS,
            "display_name": "addition (+)",
            "short_desc": "Adds values and returns the result",
            "desc": "The plus (+) operator adds values and returns the result; works with numbers, strings "
                "(concatenation, not numeric addition), dates, and lists; what a database does with a text column is "
                "the database's own rule",
            "symbol": "+",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value to add",
                    "short_desc": "A value to add",
                    "desc": "A value to add",
                },
            ),
            "varargs": True,
            "min_args": 2,
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_arg_priority": ("list", "string", "date", "number", "float", "int", "hash", "binary"),
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            list<auto> operands = map AbstractDataProvider::evalGenericExpressionValue(rec, $1, tc), exp.args;
            return dp_no_result(tc, operands) ? NOTHING : (foldl dp_add($1, $2), operands);
        },
    },
    DP_OP_MINUS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_MINUS,
            "display_name": "subtraction (-)",
            "short_desc": "Subtracts the second value from the first",
            "desc": "The minus (-) operator subtracts one value from another and returns the result; text holding a "
                "number is converted to that number (decimals or out-of-range integers as arbitrary-precision "
                "numbers, non-numeric text raises an error); what a database does with a text column is the "
                "database's own rule",
            "symbol": "-",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to subtract from",
                    "desc": "The value to subtract from (minuend)",
                    "label_after": "-",
                },
                <DataProviderArgInfo>{
                    "display_name": "Subtrahend",
                    "short_desc": "The value to subtract",
                    "desc": "The value to subtract (subtrahend)",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_first_arg": True,
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto arg0 = dp_eval_arg(rec, exp, 0, tc);
            auto arg1 = dp_eval_arg(rec, exp, 1, tc);
            return dp_no_result(tc, (arg0, arg1)) ? NOTHING : dp_sub(arg0, arg1);
        },
    },
    DP_OP_MULT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_MULT,
            "display_name": "multiplication (*)",
            "short_desc": "Multiplies numbers and returns the result",
            "desc": "The multiply (*) operator multiplies numbers and returns the result; text holding a number is "
                "converted to that number (decimals or out-of-range integers as arbitrary-precision numbers, "
                "non-numeric text raises an error); what a database does with a text column is the database's own "
                "rule",
            "symbol": "*",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value to multiply",
                    "short_desc": "A value to multiply",
                    "desc": "A value to multiply",
                },
            ),
            "varargs": True,
            "min_args": 2,
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_arg_priority": ("number", "float", "int"),
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            list<auto> operands = map AbstractDataProvider::evalGenericExpressionValue(rec, $1, tc), exp.args;
            return dp_no_result(tc, operands) ? NOTHING : (foldl dp_mul($1, $2), operands);
        },
    },
    DP_OP_DIV: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_DIV,
            "display_name": "division (/)",
            "short_desc": "Divides the first number by the second",
            "desc": "The division (/) operator divides the first number by the second and returns the result; text "
                "holding a number is converted to that number (decimals or out-of-range integers as "
                "arbitrary-precision numbers, non-numeric text raises an error); what a database does with a text "
                "column is the database's own rule.\n\n"
                "A `DIVISION-BY-ZERO` exception is thrown if the second argument is zero",
            "symbol": "/",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType, DataProviderSignatureNumberType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Dividend",
                    "short_desc": "The value to divide",
                    "desc": "The value to divide (dividend)",
                    "label_after": "/",
                },
                <DataProviderArgInfo>{
                    "display_name": "Divisor",
                    "short_desc": "The divisor",
                    "desc": "The divisor",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_arg_priority": ("number", "float", "int"),
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto arg0 = dp_eval_arg(rec, exp, 0, tc);
            auto arg1 = dp_eval_arg(rec, exp, 1, tc);
            return dp_no_result(tc, (arg0, arg1)) ? NOTHING : dp_div(arg0, arg1);
        },
    },

    # --- Ternary ---
    DP_OP_TERNARY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TERNARY,
            "display_name": "ternary (?:)",
            "short_desc": "Gives the second value when the condition is true, and the third otherwise",
            "desc": "Evaluates the first argument as a boolean; if true, returns the second argument; "
                "otherwise returns the third argument",
            "symbol": "?:",
            "render_template": "$arg[0] ? $arg[1] : $arg[2]",
            "groups": "Logical",
            "args": (DataProviderSignatureBoolType, DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Condition",
                    "short_desc": "The condition that decides which value is given",
                    "desc": "The condition that decides which value is given",
                    "label_after": "?",
                },
                <DataProviderArgInfo>{
                    "display_name": "True value",
                    "short_desc": "The value to return if the condition is true",
                    "desc": "The value to return if the condition is true",
                    "label_after": ":",
                },
                <DataProviderArgInfo>{
                    "display_name": "False value",
                    "short_desc": "The value to return if the condition is false",
                    "desc": "The value to return if the condition is false",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc) ? dp_eval_arg(rec, exp, 1, tc) : dp_eval_arg(rec, exp, 2, tc);
        },
    },

    # --- String operations ---
    DP_OP_STARTS_WITH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_STARTS_WITH,
            "display_name": "starts with",
            "short_desc": "Returns True if the string starts with the given characters",
            "desc": "Returns `True` if the given value starts with the given characters when converted to a string",
            "symbol": "startsWith",
            "render_template": "$arg[0].startsWith($arg[1], $arg[2])",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string value to check",
                    "desc": "The string value to check",
                    "label_after": "starts with",
                },
                <DataProviderArgInfo>{
                    "display_name": "Start string",
                    "short_desc": "The characters to check at the beginning",
                    "desc": "The characters to check at the beginning of the first argument",
                },
                <DataProviderArgInfo>{
                    "display_name": "Case / locale options",
                    "short_desc": "Bool ignore-case flag or locale options hash",
                    "desc": "If a bool is supplied, `True` ignores case. If a hash is supplied, it must contain "
                        "a string `locale` key and is evaluated with locale-sensitive ICU collation; supported "
                        "options include `strength`, `normalization`, and `case_level`. Default: `False`",
                    "default_value": False,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_starts_with(), rec, exp, tc, \dp_values_starts_with()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_starts_with(), rec, exp, tc, \dp_values_starts_with());
        },
    },
    DP_OP_ENDS_WITH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_ENDS_WITH,
            "display_name": "ends with",
            "short_desc": "Returns True if the string ends with the given characters",
            "desc": "Returns `True` if the given string ends with the given characters",
            "symbol": "endsWith",
            "render_template": "$arg[0].endsWith($arg[1], $arg[2])",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string value to check",
                    "desc": "The string value to check",
                    "label_after": "ends with",
                },
                <DataProviderArgInfo>{
                    "display_name": "End string",
                    "short_desc": "The characters to check at the end",
                    "desc": "The characters to check at the end of the first argument",
                },
                <DataProviderArgInfo>{
                    "display_name": "Case / locale options",
                    "short_desc": "Bool ignore-case flag or locale options hash",
                    "desc": "If a bool is supplied, `True` ignores case. If a hash is supplied, it must contain "
                        "a string `locale` key and is evaluated with locale-sensitive ICU collation; supported "
                        "options include `strength`, `normalization`, and `case_level`. Default: `False`",
                    "default_value": False,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_ends_with(), rec, exp, tc, \dp_values_ends_with()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_ends_with(), rec, exp, tc, \dp_values_ends_with());
        },
    },
    DP_OP_CONTAINS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_CONTAINS,
            "display_name": "contains",
            "short_desc": "Returns True if the string contains the given substring",
            "desc": "Returns `True` if the given string contains the given characters",
            "symbol": "contains",
            "render_template": "$arg[0] contains $arg[1]",
            "groups": "Comparison",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string value to check",
                    "desc": "The string value to check",
                    "label_after": "contains",
                },
                <DataProviderArgInfo>{
                    "display_name": "Substring",
                    "short_desc": "The substring to search for",
                    "desc": "The characters to check if they are anywhere in the first argument",
                },
                <DataProviderArgInfo>{
                    "display_name": "Case / locale options",
                    "short_desc": "Bool ignore-case flag or locale options hash",
                    "desc": "If a bool is supplied, `True` ignores case. If a hash is supplied, it must contain "
                        "a string `locale` key and is evaluated with locale-sensitive ICU collation; supported "
                        "options include `strength`, `normalization`, and `case_level`. Default: `False`",
                    "default_value": False,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_contains(), rec, exp, tc, \dp_values_contains()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_contains(), rec, exp, tc, \dp_values_contains());
        },
    },
    DP_OP_LIST_CONTAINS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_LIST_CONTAINS,
            "display_name": "list contains",
            "short_desc": "Returns True if the list contains the given element",
            "desc": "Returns `True` if the given list contains the given element",
            "symbol": "listContains",
            "render_template": "$arg[0] list-contains $arg[1]",
            "groups": "Comparison",
            "args": (DataProviderSignatureListType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "List value",
                    "short_desc": "The list to check",
                    "desc": "The list value to check",
                    "label_after": "contains",
                },
                <DataProviderArgInfo>{
                    "display_name": "Element",
                    "short_desc": "The element to search for",
                    "desc": "The element to check if it is in the list",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            softlist<auto> l = dp_eval_arg(rec, exp, 0, tc);
            auto elem = dp_eval_arg(rec, exp, 1, tc);
            return inlist(elem, l);
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_list_contains(rec, exp, (dp_eval_arg3(rec, exp, 1, tc),), tc);
        },
    },
    DP_OP_CONTAINS_ANY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_CONTAINS_ANY,
            "display_name": "contains any",
            "short_desc": "Returns True if the string contains any of the given substrings",
            "desc": "Returns `True` if the given string contains any of the given strings.  In a condition, a last "
                "argument that is written without a value (`null`) leaves the option unset; if a field or another "
                "expression in this place has no value, the result is unknown",
            "symbol": "containsAny",
            "render_template": "$arg[0] contains-any $arg[1]",
            "groups": "Comparison",
            "args": (DataProviderSignatureStringType, DataProviderSignatureAnyType,
                DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string value to check",
                    "desc": "The string value to check",
                    "label_after": "contains any of",
                },
                <DataProviderArgInfo>{
                    "display_name": "Strings",
                    "short_desc": "The substrings to search for",
                    "desc": "The strings to check if at least one is in the first argument; pass either one list "
                        "argument or repeated string arguments",
                },
                <DataProviderArgInfo>{
                    "display_name": "Case / locale options",
                    "short_desc": "Bool ignore-case flag or locale options hash",
                    "desc": "If a bool is supplied, `True` ignores case. If a hash is supplied, it must contain "
                        "a string `locale` key and each substring is evaluated with locale-sensitive ICU collation; "
                        "supported options include `strength`, `normalization`, and `case_level`. Default: `False`",
                    "default_value": False,
                },
            ),
            "varargs": True,
            "min_args": 2,
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_contains_any(rec, exp, tc) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_contains_any(rec, exp, tc);
        },
    },
    DP_OP_LIST_CONTAINS_ANY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_LIST_CONTAINS_ANY,
            "display_name": "list contains any",
            "short_desc": "Returns True if the list contains any of the given values",
            "desc": "Returns `True` if the given list contains any of the given elements",
            "symbol": "listContainsAny",
            "render_template": "$arg[0] list-contains-any $arg[1]",
            "groups": "Comparison",
            "args": (DataProviderSignatureListType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "List value",
                    "short_desc": "The list to check",
                    "desc": "The list value to check",
                    "label_after": "contains any of",
                },
                <DataProviderArgInfo>{
                    "display_name": "Values",
                    "short_desc": "The values to search for",
                    "desc": "The values to check if at least one is in the first list; pass either one list argument "
                        "or repeated value arguments",
                },
            ),
            "varargs": True,
            "min_args": 2,
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            softlist<auto> l = dp_eval_arg(rec, exp, 0, tc);
            list<auto> vals = dp_eval_varargs_list(rec, exp, 1, exp.args.size(), tc);
            return any l.contains($1), vals;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_list_contains(rec, exp, dp_eval_varargs_list(rec, exp, 1, exp.args.size(),
                dp_condition_context(tc)), tc);
        },
    },
    DP_OP_FIND_IN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_FIND_IN,
            "display_name": "find in",
            "short_desc": "Finds a value in a list/hash by dot-notation path",
            "desc": "Searches for a value in a list and returns the first matching element, or `NOTHING`; the "
                "optional third argument gives the location of the value in each element, and an element "
                "matches when the value at that location is the value searched for.  When no element matches by "
                "location, the value itself is returned if it is an element of the list.\n\n"
                "The location is a dot-notation path: `account.id` reads the key `id` of the key `account`; "
                "`\\.` is a dot in a key (`a\\.b` reads the key `a.b`), `[n]` after a key reads an element of "
                "a list (`tags[0]`, and `tags[-1]` for the last one), a key in quotes (`'a b'`) or with `\\ ` "
                "(`a\\ b`) has a space, and a key that reads a list of hashes before the last step gives the "
                "list of the values that the rest of the path reads in each of them",
            "symbol": "findIn",
            "render_template": "findIn($arg[0], $arg[1], $arg[2])",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalSoftListType,
                DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to search for",
                    "desc": "The value to search for",
                },
                <DataProviderArgInfo>{
                    "display_name": "List",
                    "short_desc": "The list to search in",
                    "desc": "The list to search in; no value finds nothing, and a value that is not a list is a "
                        "list with that value",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value location",
                    "short_desc": "Dot-notation path to the value in list elements",
                    "desc": "The location of the value in the list elements in dot notation: `.` separates keys, "
                        "`\\.` is a dot in a key, `[n]` or `[-n]` after a key reads an element of a list, and a "
                        "key in quotes or with `\\ ` has a space",
                    "example_value": "account.id",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            softlist<auto> l = dp_eval_arg(rec, exp, 1, tc);
            # the same results as Qorus's findIn
            if (exp.args[2].val()) {
                string loc = dp_eval_arg(rec, exp, 2, tc);
                list<hash<auto>> steps = dp_find_in_location(loc);
                foreach auto e in (l) {
                    if (dp_find_in_value(e, steps) == val) {
                        return e;
                    }
                }
            }
            # the value itself, also when no element matches by location
            return inlist(val, l) ? val : NOTHING;
        },
    },

    # --- Like operator ---
    DP_OP_LIKE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_LIKE,
            "display_name": "like",
            "short_desc": "Returns True if the string matches the SQL LIKE pattern",
            "desc": "Returns `True` if the first argument matches the second using SQL LIKE pattern matching. "
                "`%` matches any sequence of characters, `_` matches any single character. "
                "An optional third argument controls case sensitivity (default: case-sensitive)",
            "symbol": "like",
            "render_template": "$arg[0] like $arg[1]",
            "groups": "Comparison",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalBoolType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string to match",
                    "desc": "The string value to match against the pattern",
                    "label_after": "like",
                },
                <DataProviderArgInfo>{
                    "display_name": "Pattern",
                    "short_desc": "LIKE pattern (% and _ wildcards)",
                    "desc": "The LIKE pattern; `%` matches any sequence of characters, `_` matches any "
                        "single character",
                    "example_value": "%example%",
                },
                <DataProviderArgInfo>{
                    "display_name": "Ignore case?",
                    "short_desc": "If True then case is ignored (default: False)",
                    "desc": "If `True` then case will be ignored; default: `False`",
                    "default_value": False,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_like(), rec, exp, tc, \dp_values_like()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_like(), rec, exp, tc, \dp_values_like());
        },
    },

    # --- Regex ---
    DP_OP_REGEX_MATCH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_REGEX_MATCH,
            "display_name": "regex match (=~)",
            "short_desc": "Returns True if the string matches the regular expression",
            "desc": "Returns `True` if the first argument matches the second as a regular expression pattern",
            "symbol": "=~",
            "render_template": "$arg[0] =~ /$arg[1]/$arg[2]",
            "groups": "Comparison",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalStringListValueType),
            "arg_info": RegularExpressionArgInfo,
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_regex_match(), rec, exp, tc, \dp_values_regex_match()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_regex_match(), rec, exp, tc, \dp_values_regex_match());
        },
    },
    DP_OP_REGEX_NMATCH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_REGEX_NMATCH,
            "display_name": "regex non-match (!~)",
            "short_desc": "Returns True if the string does not match the regular expression",
            "desc": "Returns `True` if the first argument does not match the second as a regular expression",
            "symbol": "!~",
            "render_template": "$arg[0] !~ /$arg[1]/$arg[2]",
            "groups": "Comparison",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalStringListValueType),
            "arg_info": RegularExpressionArgInfo,
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_regex_nmatch(), rec, exp, tc, \dp_values_regex_nmatch()) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_cond_text(\dp_text_regex_nmatch(), rec, exp, tc, \dp_values_regex_nmatch());
        },
    },
    DP_OP_REGEX_SUBST: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_REGEX_SUBST,
            "display_name": "regex substitution",
            "short_desc": "Performs regex substitution on a string",
            "desc": "Performs regular expression substitution on the first string using the second as the "
                "match pattern and the third as the substitution string",
            "symbol": "regexSubst",
            "render_template": "regex_subst($arg[0], /$arg[1]/, $arg[2], $arg[3])",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureStringType, DataProviderSignatureOptionalStringListValueType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string to process",
                    "desc": "The string value to be processed for substitution",
                },
                <DataProviderArgInfo>{
                    "display_name": "Regular expression",
                    "short_desc": "The regular expression to match",
                    "desc": "The regular expression pattern to match",
                },
                <DataProviderArgInfo>{
                    "display_name": "Substitution string",
                    "short_desc": "The replacement string",
                    "desc": "The replacement string; use `$1`, `$2`, etc for captured groups",
                    "label_after": "/",
                },
                <DataProviderArgInfo>{
                    "display_name": "Regex options",
                    "short_desc": "Optional regex flags",
                    "desc": "Regular expression options",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            string pattern = dp_eval_arg(rec, exp, 1, tc);
            string subst = dp_eval_arg(rec, exp, 2, tc);
            int opts;
            if (*list<auto> options = dp_eval_arg(rec, exp, 3, tc)) {
                opts = foldl $1 | $2, (map RegexOpts{$1}, options);
            }
            return regex_subst(str, pattern, subst, opts);
        },
    },
    DP_OP_REPLACE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_REPLACE,
            "display_name": "string replace",
            "short_desc": "Replaces all occurrences of a string pattern",
            "desc": "Replaces all occurrences of a pattern string with a substitution string",
            "symbol": "replace",
            "render_template": "replace($args)",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureStringType, DataProviderSignatureOptionalIntType,
                DataProviderSignatureOptionalIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string to process",
                    "desc": "The string value to be processed for replacements",
                },
                <DataProviderArgInfo>{
                    "display_name": "Pattern",
                    "short_desc": "The pattern to replace",
                    "desc": "The pattern to be replaced",
                },
                <DataProviderArgInfo>{
                    "display_name": "Substitution",
                    "short_desc": "The replacement string",
                    "desc": "The string to substitute for the pattern",
                },
                <DataProviderArgInfo>{
                    "display_name": "Start character",
                    "short_desc": "Start position (default: 0)",
                    "desc": "The start character position; negative values are offsets from the end; default: `0`",
                    "default_value": 0,
                },
                <DataProviderArgInfo>{
                    "display_name": "End character",
                    "short_desc": "End position (default: -1)",
                    "desc": "The end character position; negative values are offsets from the end; default: `-1`",
                    "default_value": -1,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            string pattern = dp_eval_arg(rec, exp, 1, tc);
            string subst = dp_eval_arg(rec, exp, 2, tc);
            *int start = dp_eval_arg(rec, exp, 3, tc);
            *int end = dp_eval_arg(rec, exp, 4, tc);
            return replace(str, pattern, subst, start, end);
        },
    },
    DP_OP_UNACCENT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_UNACCENT,
            "display_name": "remove accents",
            "short_desc": "Removes accent characters from a string",
            "desc": "Returns the string with accented characters replaced by unaccented equivalents",
            "symbol": "unaccent",
            "render_template": "$arg[0].unaccent()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to process",
                    "desc": "The string to remove accented characters from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).unaccent();
        },
    },
    DP_OP_TO_LOWER: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_LOWER,
            "display_name": "to lower case",
            "short_desc": "Converts a string to lower case",
            "desc": "Returns the string converted to all lower case",
            "symbol": "lwr",
            "render_template": "$arg[0].lwr()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to convert",
                    "desc": "The string to convert to lower case",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).lwr();
        },
    },
    DP_OP_TO_UPPER: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_UPPER,
            "display_name": "to upper case",
            "short_desc": "Converts a string to upper case",
            "desc": "Returns the string converted to all upper case",
            "symbol": "upr",
            "render_template": "$arg[0].upr()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to convert",
                    "desc": "The string to convert to upper case",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).upr();
        },
    },
    DP_OP_JOIN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_JOIN,
            "display_name": "join",
            "short_desc": "Joins list elements with a separator string",
            "desc": "Returns a string made from joining all list elements with a separator string",
            "symbol": "join",
            "render_template": "$arg[0].join($arg[1])",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureListType, DataProviderSignatureStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "List",
                    "short_desc": "The list to join",
                    "desc": "The list whose elements will be joined",
                    "label_after": "join with",
                },
                <DataProviderArgInfo>{
                    "display_name": "Separator",
                    "short_desc": "The separator string",
                    "desc": "The string to use between elements",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            softlist<auto> l = dp_eval_arg(rec, exp, 0, tc);
            auto sep = dp_eval_arg(rec, exp, 1, tc);
            if (sep.typeCode() != NT_STRING) {
                throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("join expects a string separator, got %s",
                    sep.fullType());
            }
            return l.join(sep);
        },
    },
    DP_OP_SIZE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_SIZE,
            "display_name": "size",
            "short_desc": "Returns the byte size or element count",
            "desc": "Returns the size of the operand; for strings returns byte count, for lists/hashes returns "
                "element count, for binary returns byte count",
            "symbol": "size",
            "render_template": "$arg[0].size()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to get the size of",
                    "desc": "The value to report the size for",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).size();
        },
    },
    DP_OP_LENGTH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_LENGTH,
            "display_name": "length",
            "short_desc": "Returns the character length or element count",
            "desc": "Returns the length of the operand; for strings returns character count (not byte count), "
                "for lists/hashes returns element count",
            "symbol": "length",
            "render_template": "$arg[0].length()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to get the length of",
                    "desc": "The value to report the length for",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            return val.typeCode() == NT_STRING ? val.length() : val.size();
        },
    },
    DP_OP_CHAR_WIDTH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_CHAR_WIDTH,
            "display_name": "character width",
            "short_desc": "Returns the display character width",
            "desc": "Returns the display character width of a string",
            "symbol": "width",
            "render_template": "$arg[0].width()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to measure",
                    "desc": "The string to report the character width for",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).width();
        },
    },
    DP_OP_CHAR_ENCODING: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_CHAR_ENCODING,
            "display_name": "encoding",
            "short_desc": "Returns the character encoding name",
            "desc": "Returns the character encoding name of a string",
            "symbol": "encoding",
            "render_template": "$arg[0].encoding()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to check",
                    "desc": "The string to report the encoding for",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).encoding();
        },
    },

    # --- Functions ---
    DP_FUNC_SUBSTR: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_SUBSTR,
            "display_name": "substr",
            "short_desc": "Returns a substring",
            "desc": "Returns a substring, or no value if any supplied argument has no value",
            "symbol": "substr()",
            "groups": "Data Manipulation",
            "min_args": 2,
            "args": (DataProviderSignatureOptionalStringType, DataProviderSignatureOptionalIntType,
                DataProviderSignatureOptionalIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String value",
                    "short_desc": "The string to extract from",
                    "desc": "The string value to extract the substring from",
                },
                <DataProviderArgInfo>{
                    "display_name": "Start",
                    "short_desc": "The starting character position (0-based)",
                    "desc": "The starting position; negative values are offsets from the end",
                },
                <DataProviderArgInfo>{
                    "display_name": "Length",
                    "short_desc": "Maximum number of characters",
                    "desc": "Maximum characters to return; omit for rest of string",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto str = dp_eval_arg(rec, exp, 0, tc);
            auto start = dp_eval_arg(rec, exp, 1, tc);
            if (!exists str || str.typeCode() == NT_NULL || !exists start || start.typeCode() == NT_NULL) {
                return NOTHING;
            }
            if (exp.args.size() == 2) {
                return substr(str, start);
            }
            auto len = dp_eval_arg(rec, exp, 2, tc);
            return !exists len || len.typeCode() == NT_NULL ? NOTHING : substr(str, start, len);
        },
    },
    DP_FUNC_FORMAT_DATE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_FORMAT_DATE,
            "display_name": "format_date",
            "short_desc": "Formats a date as a string",
            "desc": "Formats a date value as a string using a format template",
            "symbol": "format_date",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType, DataProviderSignatureStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date to format",
                    "short_desc": "The date/time value to format",
                    "desc": "The date/time value to format",
                },
                <DataProviderArgInfo>{
                    "display_name": "Format string",
                    "short_desc": "The format template string",
                    "desc": "The format string; common codes: `YYYY` (year), `MM` (month), `DD` (day), "
                        "`HH` (hour), `mm` (minute), `SS` (second), `us` (microseconds)",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            date d = dp_eval_arg(rec, exp, 0, tc);
            string fmt = dp_eval_arg(rec, exp, 1, tc);
            return format_date(fmt, d);
        },
    },
    DP_FUNC_FORMAT_NUMBER: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_FORMAT_NUMBER,
            "display_name": "format_number",
            "short_desc": "Formats a number as a string",
            "desc": "Formats a number as a string with configurable separators and precision; an argument that "
                "is missing or has no value takes its default",
            "symbol": "format_number()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalStringType,
                DataProviderSignatureOptionalStringType, DataProviderSignatureOptionalIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Number",
                    "short_desc": "The number to format",
                    "desc": "The number value to format",
                },
                <DataProviderArgInfo>{
                    "display_name": "Thousands separator",
                    "short_desc": "Thousands separator (default: ',')",
                    "desc": "The thousands separator: a single character, or `?` or an empty string for no "
                        "thousands separator; a longer string raises a `FORMAT-NUMBER-ERROR`; default: `,`",
                    "default_value": ",",
                },
                <DataProviderArgInfo>{
                    "display_name": "Decimal separator",
                    "short_desc": "Decimal separator (default: '.')",
                    "desc": "The decimal separator: a single character, or a `FORMAT-NUMBER-ERROR` is raised; with "
                        "a precision of `0` there is no decimal separator, and this argument is not evaluated; "
                        "default: `.`",
                    "default_value": ".",
                },
                <DataProviderArgInfo>{
                    "display_name": "Precision",
                    "short_desc": "Digits after decimal (default: 2)",
                    "desc": "Number of digits after the decimal point; a negative value raises a "
                        "`FORMAT-NUMBER-ERROR`; default: `2`",
                    "default_value": 2,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto n = dp_eval_arg(rec, exp, 0, tc);
            # an argument that is missing or has no value takes its default, as in Qorus
            *string ts = dp_eval_arg(rec, exp, 1, tc) ?? ",";
            if (ts.val() && ts.length() > 1) {
                throw "FORMAT-NUMBER-ERROR", sprintf("The thousands separator %y has length %d; this must be a "
                    "single-character string (i.e. with length = 1)", ts, ts.length());
            }
            int dec = dp_eval_arg(rec, exp, 3, tc) ?? 2;
            if (dec < 0) {
                throw "FORMAT-NUMBER-ERROR", sprintf("Negative value (%d) provided for the number of decimals when "
                    "formatting number %y; the number of decimals must be >= 0", dec, n);
            }
            string ds;
            if (dec > 0) {
                ds = dp_eval_arg(rec, exp, 2, tc) ?? ".";
                if (ds.length() != 1) {
                    throw "FORMAT-NUMBER-ERROR", sprintf("The decimal separator %y has length %d; this must be a "
                        "single-character string (i.e. with length = 1)", ds, ds.length());
                }
            } else {
                ds = ".";
            }
            # no thousands separator is "?" in the format; an empty separator means no thousands separator
            string fmt = sprintf("%s%s%d", ts.val() ? ts : "?", ds, dec);
            return format_number(fmt, n);
        },
    },
    DP_FUNC_SPLIT_REGEX: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_SPLIT_REGEX,
            "display_name": "split_regex",
            "short_desc": "Splits a string by regex pattern",
            "desc": "Splits a string according to a regular expression pattern and returns a list of substrings",
            "symbol": "split_regex()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalStringListValueType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String to split",
                    "short_desc": "The string to split",
                    "desc": "The string to split",
                },
                <DataProviderArgInfo>{
                    "display_name": "Pattern",
                    "short_desc": "The regular expression pattern",
                    "desc": "The regular expression pattern to split by",
                },
                <DataProviderArgInfo>{
                    "display_name": "Regex options",
                    "short_desc": "Regular expression options",
                    "desc": "Optional regular expression options",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            string pattern = dp_eval_arg(rec, exp, 1, tc);
            int opts;
            if (*list<auto> options = dp_eval_arg(rec, exp, 2, tc)) {
                opts = foldl $1 | $2, (map RegexOpts{$1}, options);
            }
            return str.splitRegex(pattern, opts);
        },
    },
    DP_FUNC_SPLIT_QUOTED: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_SPLIT_QUOTED,
            "display_name": "split_quoted",
            "short_desc": "Splits a string respecting quotes",
            "desc": "Splits a string by a separator, optionally respecting quoted fields",
            "symbol": "split_quoted()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalStringType, DataProviderSignatureOptionalBoolType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String to split",
                    "short_desc": "The string to split",
                    "desc": "The string to split",
                },
                <DataProviderArgInfo>{
                    "display_name": "Separator",
                    "short_desc": "The separator string",
                    "desc": "The separator string",
                    "example_value": ",",
                },
                <DataProviderArgInfo>{
                    "display_name": "Quote character",
                    "short_desc": "The quote character",
                    "desc": "The quote character for quoted fields",
                    "example_value": "\"",
                },
                <DataProviderArgInfo>{
                    "display_name": "Trim unquoted?",
                    "short_desc": "Trim whitespace from unquoted fields",
                    "desc": "If true, unquoted fields are trimmed of leading/trailing whitespace",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            string sep = dp_eval_arg(rec, exp, 1, tc);
            *string quote = dp_eval_arg(rec, exp, 2, tc);
            *bool trim_unquoted = dp_eval_arg(rec, exp, 3, tc);
            return str.split(sep, quote, trim_unquoted);
        },
    },

    # --- Encoding/Decoding ---
    DP_OP_TO_HEX: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_HEX,
            "display_name": "to hex",
            "short_desc": "Converts data to a hex string",
            "desc": "Returns the input converted to a hex string",
            "symbol": "toHex",
            "render_template": "$arg[0].toHex()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureDataType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The string or binary value to convert to a hex string",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).toHex();
        },
    },
    DP_OP_TO_BASE64: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_BASE64,
            "display_name": "to base64",
            "short_desc": "Converts data to a base64 string",
            "desc": "Returns the input data encoded as a base64 string",
            "symbol": "toBase64",
            "render_template": "$arg[0].toBase64($arg[1])",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureDataType, DataProviderSignatureOptionalIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to encode",
                    "desc": "The string or binary value to encode as base64",
                },
                <DataProviderArgInfo>{
                    "display_name": "Max line length",
                    "short_desc": "Maximum line length for output",
                    "desc": "Maximum line length; negative or omitted means no limit",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            int mll = dp_eval_arg(rec, exp, 1, tc) ?? -1;
            return dp_eval_arg(rec, exp, 0, tc).toBase64(mll);
        },
    },
    DP_OP_TO_BASE64_URL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_BASE64_URL,
            "display_name": "to base64-url",
            "short_desc": "Converts data to base64-URL encoding (RFC 4648)",
            "desc": "Returns the input data in base64-URL encoding per RFC 4648",
            "symbol": "toBase64Url",
            "render_template": "$arg[0].toBase64Url()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureDataType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to encode",
                    "desc": "The string or binary value to encode in base64-URL encoding",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).toBase64Url();
        },
    },
    DP_FUNC_PARSE_HEX: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_HEX,
            "display_name": "parse_hex",
            "short_desc": "Parses a hex string to binary",
            "desc": "Parses a hex string and returns the binary value",
            "symbol": "parse_hex()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Hex string",
                    "short_desc": "The hex string to parse",
                    "desc": "The string of hexadecimal characters to parse to binary",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."binary",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_hex_string(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_PARSE_BASE64: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_BASE64,
            "display_name": "parse_base64",
            "short_desc": "Parses a base64 string to binary",
            "desc": "Parses a base64-encoded string and returns the binary value",
            "symbol": "parse_base64()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Base64 string",
                    "short_desc": "The base64 string to parse",
                    "desc": "The base64-encoded string to parse",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."binary",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_base64_string(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_PARSE_BASE64_URL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_BASE64_URL,
            "display_name": "parse_base64_url",
            "short_desc": "Parses a base64-URL string to binary",
            "desc": "Parses a base64-URL-encoded string (RFC 4648) and returns the binary value",
            "symbol": "parse_base64_url()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureDataType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Base64-URL string",
                    "short_desc": "The base64-URL string to parse",
                    "desc": "The base64-URL-encoded string to parse",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."binary",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_base64_url_string(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_PARSE_BASE64_TO_STRING: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_BASE64_TO_STRING,
            "display_name": "parse_base64_to_string",
            "short_desc": "Parses a base64 string to a string",
            "desc": "Parses a base64-encoded string and returns a string with optional encoding",
            "symbol": "parse_base64_to_string()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Base64 string",
                    "short_desc": "The base64 string to parse",
                    "desc": "The base64-encoded string to parse",
                },
                <DataProviderArgInfo>{
                    "display_name": "Encoding",
                    "short_desc": "The string encoding (default: UTF-8)",
                    "desc": "The encoding for the output string; default: `UTF-8`",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_base64_string_to_string(dp_eval_arg(rec, exp, 0, tc),
                dp_eval_arg(rec, exp, 1, tc));
        },
    },
    DP_FUNC_PARSE_BASE64_URL_TO_STRING: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_BASE64_URL_TO_STRING,
            "display_name": "parse_base64_url_to_string",
            "short_desc": "Parses a base64-URL string to a string",
            "desc": "Parses a base64-URL-encoded string (RFC 4648) and returns a string",
            "symbol": "parse_base64_url_to_string()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureDataType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Base64-URL string",
                    "short_desc": "The base64-URL string to parse",
                    "desc": "The base64-URL-encoded string to parse",
                },
                <DataProviderArgInfo>{
                    "display_name": "Encoding",
                    "short_desc": "The string encoding (default: UTF-8)",
                    "desc": "The encoding for the output string; default: `UTF-8`",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_base64_url_string_to_string(dp_eval_arg(rec, exp, 0, tc),
                dp_eval_arg(rec, exp, 1, tc));
        },
    },
    DP_FUNC_ENCODE_URL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_ENCODE_URL,
            "display_name": "encode_url",
            "short_desc": "URL-encodes a string",
            "desc": "Encodes a string with URL percent-encoding",
            "symbol": "encode_url()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureOptionalBoolType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to encode",
                    "desc": "The string to encode with URL encoding",
                },
                <DataProviderArgInfo>{
                    "display_name": "Encode all?",
                    "short_desc": "Also encode RFC 3986 reserved characters",
                    "desc": "If `true`, also encodes reserved characters per RFC 3986",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string val = dp_eval_arg(rec, exp, 0, tc);
            *bool all = dp_eval_arg(rec, exp, 1, tc);
            return encode_url(val, all);
        },
    },
    DP_FUNC_DECODE_URL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_DECODE_URL,
            "display_name": "decode_url",
            "short_desc": "Decodes a URL-encoded string",
            "desc": "Decodes percent-encoded characters in a URL string",
            "symbol": "decode_url()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The URL-encoded string to decode",
                    "desc": "The URL-encoded string to decode",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return decode_url(dp_eval_arg(rec, exp, 0, tc));
        },
    },

    # --- Crypto ---
    DP_FUNC_DIGEST: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_DIGEST,
            "display_name": "digest",
            "short_desc": "Computes a cryptographic digest",
            "desc": "Returns the cryptographic digest of the input data in the requested output "
                "encoding: `hex` (the default) and `base64` return a string, `binary` returns the "
                "raw digest as a binary value",
            "symbol": "get_digest()",
            "groups": "Encryption and Hashing",
            "args": (DataProviderSignatureDataType, DataProviderSignatureStringType,
                DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to compute the digest for",
                    "desc": "The string or binary value to compute the digest for",
                },
                <DataProviderArgInfo>{
                    "display_name": "Digest algorithm",
                    "short_desc": "The algorithm (e.g., 'sha256', 'md5')",
                    "desc": "The cryptographic algorithm to use",
                },
                <DataProviderArgInfo>{
                    "display_name": "Output encoding",
                    "short_desc": "Output encoding: \"hex\" (default), \"base64\", or \"binary\"",
                    "desc": "The encoding of the returned digest; `hex` (the default) and `base64` "
                        "return a string, `binary` returns the raw digest as a binary value",
                    "allowed_values": (
                        <AllowedValueInfo>{"value": "hex", "display_name": "Hexadecimal"},
                        <AllowedValueInfo>{"value": "base64", "display_name": "Base64"},
                        <AllowedValueInfo>{"value": "binary", "display_name": "Binary"},
                    ),
                },
            ),
            "return_type": AbstractDataProviderTypeMap."data",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            data val = dp_eval_arg(rec, exp, 0, tc);
            string d = dp_eval_arg(rec, exp, 1, tc);
            *string enc = dp_eval_arg(rec, exp, 2, tc);
            binary b = digest(d, val);
            switch (exists enc ? enc.lwr() : "hex") {
                case "hex":
                    return b.toHex();
                case "base64":
                    return make_base64_string(b);
                case "binary":
                    return b;
            }
            throw "DIGEST-ERROR", sprintf("invalid digest output encoding %y; expected \"hex\", "
                "\"base64\", or \"binary\"", enc);
        },
    },
    DP_FUNC_HMAC: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_HMAC,
            "display_name": "hmac",
            "short_desc": "Computes an HMAC (hex string)",
            "desc": "Returns the HMAC of the input data and key as a hex string",
            "symbol": "get_hmac()",
            "groups": "Encryption and Hashing",
            "args": (DataProviderSignatureDataType, DataProviderSignatureStringType,
                DataProviderSignatureDataType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to compute the HMAC for",
                    "desc": "The string or binary value to compute the HMAC for",
                },
                <DataProviderArgInfo>{
                    "display_name": "Digest algorithm",
                    "short_desc": "The algorithm (e.g., 'sha256')",
                    "desc": "The cryptographic algorithm to use",
                },
                <DataProviderArgInfo>{
                    "display_name": "Key",
                    "short_desc": "The secret key",
                    "desc": "The secret key for the HMAC",
                    "sensitive": True,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            data val = dp_eval_arg(rec, exp, 0, tc);
            string d = dp_eval_arg(rec, exp, 1, tc);
            data key = dp_eval_arg(rec, exp, 2, tc);
            return hmac(d, val, key).toHex();
        },
    },
    DP_FUNC_ENCRYPT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_ENCRYPT,
            "display_name": "encrypt",
            "short_desc": "Encrypts data",
            "desc": "Returns encrypted data as a hex string; with an authenticated algorithm such as "
                "aes256 (recommended), a tag is added at the end and, if no initialization vector is "
                "given, a random nonce at the start",
            "symbol": "encrypt()",
            "groups": "Encryption and Hashing",
            "args": (DataProviderSignatureDataType, DataProviderSignatureStringType,
                DataProviderSignatureDataType, DataProviderSignatureOptionalDataType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to encrypt",
                    "desc": "The data to encrypt",
                },
                <DataProviderArgInfo>{
                    "display_name": "Cipher",
                    "short_desc": "The encryption algorithm",
                    "desc": "The encryption algorithm to use",
                },
                <DataProviderArgInfo>{
                    "display_name": "Key",
                    "short_desc": "The encryption key",
                    "desc": "The encryption key",
                    "sensitive": True,
                },
                <DataProviderArgInfo>{
                    "display_name": "IV",
                    "short_desc": "Optional initialization vector",
                    "desc": "Optional initialization vector or nonce",
                    "sensitive": True,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            data val = dp_eval_arg(rec, exp, 0, tc);
            string cipher = dp_eval_arg(rec, exp, 1, tc);
            data key = dp_eval_arg(rec, exp, 2, tc);
            *data iv = dp_eval_arg(rec, exp, 3, tc);
            return dp_encrypt(cipher, val, key, iv).toHex();
        },
    },
    DP_FUNC_DECRYPT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_DECRYPT,
            "display_name": "decrypt",
            "short_desc": "Decrypts data",
            "desc": "Returns decrypted binary data; with an authenticated algorithm such as aes256, the "
                "value must hold the tag and, if no initialization vector is given, the nonce that "
                "the encryption added",
            "symbol": "decrypt()",
            "groups": "Encryption and Hashing",
            "args": (DataProviderSignatureDataType, DataProviderSignatureStringType,
                DataProviderSignatureDataType, DataProviderSignatureOptionalDataType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to decrypt",
                    "desc": "The data to decrypt",
                },
                <DataProviderArgInfo>{
                    "display_name": "Cipher",
                    "short_desc": "The decryption algorithm",
                    "desc": "The decryption algorithm to use",
                },
                <DataProviderArgInfo>{
                    "display_name": "Key",
                    "short_desc": "The decryption key",
                    "desc": "The decryption key",
                    "sensitive": True,
                },
                <DataProviderArgInfo>{
                    "display_name": "IV",
                    "short_desc": "Optional initialization vector",
                    "desc": "Optional initialization vector or nonce",
                    "sensitive": True,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."binary",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            data val = dp_eval_arg(rec, exp, 0, tc);
            string cipher = dp_eval_arg(rec, exp, 1, tc);
            data key = dp_eval_arg(rec, exp, 2, tc);
            *data iv = dp_eval_arg(rec, exp, 3, tc);
            return dp_decrypt(cipher, val, key, iv);
        },
    },

    # --- Type conversions ---
    DP_OP_TO_STRING: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_STRING,
            "display_name": "to string",
            "short_desc": "Converts a value to a string",
            "desc": "Converts data directly to a string",
            "symbol": "toString",
            "render_template": "$arg[0].toString($arg[1])",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to a string",
                },
                <DataProviderArgInfo>{
                    "display_name": "Encoding",
                    "short_desc": "String encoding (default: UTF-8)",
                    "desc": "The encoding for the output string; default: `UTF-8`",
                    "default_value": "UTF-8",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            *data enc = dp_eval_arg(rec, exp, 1, tc);
            return val.toString(enc);
        },
    },
    DP_OP_TO_INT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_INT,
            "display_name": "to int",
            "short_desc": "Converts a value to an integer",
            "desc": "Converts data directly to an integer",
            "symbol": "toInt",
            "render_template": "$arg[0].toInt()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to an integer",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).toInt();
        },
    },
    DP_OP_TO_FLOAT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_FLOAT,
            "display_name": "to float",
            "short_desc": "Converts a value to a float",
            "desc": "Converts data directly to a floating-point number",
            "symbol": "toFloat",
            "render_template": "$arg[0].toFloat()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to a float",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."float",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).toFloat();
        },
    },
    DP_OP_TO_NUMBER: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_NUMBER,
            "display_name": "to number",
            "short_desc": "Converts a value to an arbitrary-precision number",
            "desc": "Converts data directly to an arbitrary-precision floating-point number",
            "symbol": "toNumber",
            "render_template": "$arg[0].toNumber()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to a number",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."number",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            # a float is the number that its decimal digits give
            return val.typeCode() == NT_FLOAT ? DataProvider::floatToNumber(val) : val.toNumber();
        },
    },
    DP_OP_TO_BOOL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_BOOL,
            "display_name": "to bool",
            "short_desc": "Converts a value to a boolean",
            "desc": "Converts data directly to a boolean",
            "symbol": "toBool",
            "render_template": "$arg[0].toBool()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to a boolean",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_eval_arg(rec, exp, 0, tc).toBool();
        },
    },
    DP_OP_TO_DATE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_TO_DATE,
            "display_name": "to date",
            "short_desc": "Converts a value to a date",
            "desc": "Converts data to a date; ISO 8601 formats are supported implicitly.  With a list of date "
                "masks, the first mask that matches the whole text exactly gives the date, as with `parse_date()`, "
                "and an error is raised if none matches or if there is no value",
            "symbol": "toDate",
            "render_template": "$arg[0].toDate($arg[1])",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType, DpDateMaskSignatureType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to convert",
                    "desc": "The value to convert to a date",
                    "example_value": "2025-10-31T09:53:14.298750Z",
                },
                <DataProviderArgInfo>{
                    "display_name": "Mask",
                    "short_desc": "Optional date format mask or list of masks",
                    "desc": "The date format mask (e.g., `DD/MM/YYYY HH:mm:SS`), or a list of masks tried in their "
                        "order, the first one that matches the whole text giving the date",
                    "example_value": "DD/MM/YYYY HH:mm:SS",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            auto mask_arg = dp_eval_arg(rec, exp, 1, tc);
            if (mask_arg.typeCode() == NT_LIST) {
                # a list of masks: the first one that matches the whole text exactly (DataProvider 3.17); this
                # expression always gives a date, so no value is an error here (parse_date() gives no value for it)
                *date rv = dp_parse_date_masks(exp.exp, val, mask_arg);
                if (!exists rv) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("%s with a list of date masks expects a string "
                        "or a date; got no value", exp.exp);
                }
                return rv;
            }
            *string mask = mask_arg;
            int t = val.typeCode();
            switch (t) {
                case NT_HASH:
                case NT_LIST:
                case NT_BINARY:
                case NT_OBJECT:
                    throw "DATE-INPUT-ERROR", sprintf("Cannot convert value of type %y to date", val.fullType());
            }
            return exists mask ? date(val.toString(), mask) : date(val);
        },
    },

    # --- strict parsing (@since DataProvider 3.17) ---
    DP_FUNC_PARSE_INT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_PARSE_INT,
            "display_name": "parse integer",
            "short_desc": "Parses text as an integer; invalid text is an error, never 0",
            "desc": "Parses text as an integer.  The text must be an optional sign (`+` or `-`) followed by decimal "
                "digits, with nothing before or after them: no spaces, no line break, no decimal point and no "
                "thousands separator.  An integer is returned as it is, and no value gives no value.  Any other "
                "text, an empty string, a value of another type or a number outside the range of a 64-bit integer "
                "raises an error; the result is never `0` for invalid input",
            "symbol": "parse_int()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Text",
                    "short_desc": "The text to parse",
                    "desc": "The text to parse as an integer, such as `-42`",
                    "example_value": "-42",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*int",
        },
        "impl": \dp_parse_int(),
    },
    DP_FUNC_PARSE_NUMBER: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_PARSE_NUMBER,
            "display_name": "parse number",
            "short_desc": "Parses text as a number with at most the given decimal places; invalid text is an error",
            "desc": "Parses text as an arbitrary-precision number.  The text must be an optional sign (`+` or `-`), "
                "decimal digits and optionally a point (`.`) followed by decimal digits, with nothing before or "
                "after them: no spaces, no line break, no exponent and no thousands separator.  The scale is the "
                "number of decimal places allowed: text with fewer is accepted, and text with more raises an error; "
                "the value is never rounded.  The scale must be an integer of zero or more.  An integer is returned "
                "as a number, and no value gives no value.  Any other text, an empty string or a value of another "
                "type raises an error; the result is never `0` for invalid input",
            "symbol": "parse_number()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Text",
                    "short_desc": "The text to parse",
                    "desc": "The text to parse as a number, such as `-12.50`",
                    "example_value": "-12.50",
                },
                <DataProviderArgInfo>{
                    "display_name": "Scale",
                    "short_desc": "The number of decimal places allowed",
                    "desc": "The largest number of decimal places that the text can have; an integer of zero or "
                        "more",
                    "example_value": 2,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*number",
        },
        "impl": \dp_parse_number(),
    },
    DP_FUNC_PARSE_DATE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_PARSE_DATE,
            "display_name": "parse date",
            "short_desc": "Parses text as a date with the first of a list of masks that matches it exactly",
            "desc": "Parses text as a date with a list of date masks (such as `YYYY-MM-DD`), tried in their order: "
                "the first mask that matches the whole text exactly gives the date.  A mask matches only if it "
                "reads all of the text and the date that it gives, formatted with the same mask, is the text as it "
                "is, including the case of month and day names.  A date is returned as it is, and no value gives no "
                "value.  If no mask matches, or the value is not text or a date, an error is raised",
            "symbol": "parse_date()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType, DpStringListSignatureType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Text",
                    "short_desc": "The text to parse",
                    "desc": "The text to parse as a date",
                    "example_value": "31/10/2025",
                },
                <DataProviderArgInfo>{
                    "display_name": "Masks",
                    "short_desc": "The date masks, tried in their order",
                    "desc": "A non-empty list of date masks, such as `YYYY-MM-DD` and `DD/MM/YYYY`; the first one "
                        "that matches the whole text gives the date",
                    "example_value": ("YYYY-MM-DD", "DD/MM/YYYY"),
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto masks = dp_eval_arg(rec, exp, 1, tc);
            return dp_parse_date_masks(exp.exp, dp_eval_arg(rec, exp, 0, tc), masks);
        },
    },
    DP_FUNC_IS_BLANK: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_IS_BLANK,
            "display_name": "is blank",
            "short_desc": "True when the value is absent or text of only whitespace",
            "desc": "Returns `True` if the value is absent (no value or `NULL`), an empty string, or a string made "
                "only of whitespace: spaces, tabs, line breaks and the other Unicode space characters.  Any other "
                "value is not blank, including `0`, `False`, an empty list and an empty hash",
            "symbol": "is_blank()",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to check",
                    "desc": "The value to check for being blank",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_is_blank(dp_eval_arg(rec, exp, 0, tc));
        },
    },

    # --- type test, durations, strict booleans and formatting (@since DataProvider 3.18) ---
    DP_FUNC_IS_TYPE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_IS_TYPE,
            "display_name": "is type",
            "short_desc": "True when the value has the type named",
            "desc": "Returns `True` only when the value has the type named: `date` (absolute or relative), `int`, "
                "`number`, `float`, `string`, `bool`, `binary`, `list` or `hash`.  No value and `NULL` have none of "
                "these types.  The type name must be written in the expression as a string literal, such as "
                "`is_type(@value, \"date\")`; another type name, or a type name taken from a field, a template "
                "reference or another expression, is an error when the expression is validated",
            "symbol": "is_type()",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureStringValueType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to check",
                    "desc": "The value whose type is checked",
                },
                <DataProviderArgInfo>{
                    "display_name": "Type",
                    "short_desc": "The type name, written as a string literal",
                    "literal": True,
                    "desc": "The name of the type, written as a string literal: `date`, `int`, `number`, `float`, "
                        "`string`, `bool`, `binary`, `list` or `hash`",
                    "allowed_values": (
                        <AllowedValueInfo>{"value": "date", "desc": "An absolute or relative date"},
                        <AllowedValueInfo>{"value": "int", "desc": "An integer"},
                        <AllowedValueInfo>{"value": "number", "desc": "An arbitrary-precision number"},
                        <AllowedValueInfo>{"value": "float", "desc": "A floating-point number"},
                        <AllowedValueInfo>{"value": "string", "desc": "A string"},
                        <AllowedValueInfo>{"value": "bool", "desc": "A boolean"},
                        <AllowedValueInfo>{"value": "binary", "desc": "A binary value"},
                        <AllowedValueInfo>{"value": "list", "desc": "A list"},
                        <AllowedValueInfo>{"value": "hash", "desc": "A hash"},
                    ),
                    "example_value": "date",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": \dp_is_type(),
    },
    DP_FUNC_DURATION_MS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_DURATION_MS,
            "display_name": "duration in milliseconds",
            "short_desc": "Returns a duration as an integer number of milliseconds",
            "desc": "Returns a duration (a relative date, such as `PT1H30M`) as an integer number of milliseconds; a "
                "part of a millisecond is truncated toward zero.  No value gives no value.  An absolute date, a "
                "value of another type, or a duration with years or months, which have no fixed length, raises an "
                "error",
            "symbol": "duration_ms()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Duration",
                    "short_desc": "The duration",
                    "desc": "The duration, a relative date such as `PT1H30M` or the difference of two dates",
                    "example_value": PT1H30M,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*int",
        },
        "impl": \dp_duration_ms(),
    },
    DP_FUNC_PARSE_BOOL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_PARSE_BOOL,
            "display_name": "parse boolean",
            "short_desc": "Parses text as a boolean; invalid text is an error, never False",
            "desc": "Parses text as a boolean.  The text must be `true` or `false`, in any case of its letters (such "
                "as `TRUE` or `False`), or `1` or `0`, with nothing before or after it: no spaces and no line "
                "break.  A boolean is returned as it is, and no value gives no value.  Any other text, an empty "
                "string or a value of another type raises an error; the result is never `False` for invalid input",
            "symbol": "parse_bool()",
            "groups": "Data Conversion",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Text",
                    "short_desc": "The text to parse",
                    "desc": "The text to parse as a boolean: `true`, `false`, `1` or `0`",
                    "example_value": "true",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."*bool",
        },
        "impl": \dp_parse_bool(),
    },
    DP_FUNC_FORMAT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_FORMAT,
            "display_name": "format",
            "short_desc": "Formats values with a format string written in the expression",
            "desc": "Formats values with a format string and the rules of Qore's `sprintf()`, including `%y` for "
                "any value: the result is the same as that of `sprintf()`.  The format string must be written in "
                "the expression as a string literal, such as `format(\"%s: %y\", @id, @data)`; a format string "
                "taken from a field, a template reference or another expression is an error when the expression "
                "is validated.  The number of values given must be the number of values that the format string "
                "takes (`%%` is a percent sign and takes none); a field width or precision can be at most 1024.  A "
                "value that is missing is formatted as such, also in a condition",
            "symbol": "format()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringValueType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Format",
                    "short_desc": "The format string, written as a string literal",
                    "literal": True,
                    "desc": "The format string, written as a string literal, with the conversions of Qore's "
                        "`sprintf()`, such as `%s`, `%d` and `%y`",
                    "example_value": "%s: %y",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to format",
                    "desc": "A value for the next conversion of the format string",
                },
            ),
            "varargs": True,
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": \dp_format(),
    },

    # --- now() function ---
    DP_FUNC_NOW: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_NOW,
            "display_name": "now",
            "short_desc": "Returns the current date/time with microsecond precision",
            "desc": "Returns the current time, which can be the transaction start on a database",
            "symbol": "now()",
            "groups": "Date/Time",
            "args": (),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return now_us();
        },
    },
    DP_FUNC_STATEMENT_TIME: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_STATEMENT_TIME,
            "display_name": "statement_time",
            "short_desc": "Returns the statement time",
            "desc": "Reads the clock no earlier than statement start, or on each evaluation in memory",
            "symbol": "statement_time()",
            "groups": "Date/Time",
            "args": (),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return now_us();
        },
    },

    # --- Duration functions ---
    DP_FUNC_YEARS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_YEARS,
            "display_name": "years",
            "short_desc": "Returns a relative date/time value representing the given number of years",
            "desc": "Returns a relative date/time value representing the given number of years; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "years()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Years",
                    "short_desc": "The number of years",
                    "desc": "The number of years for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::months(dp_eval_arg(rec, exp, 0, tc) * 12);
        },
    },
    DP_FUNC_MONTHS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MONTHS,
            "display_name": "months",
            "short_desc": "Returns a relative date/time value representing the given number of months",
            "desc": "Returns a relative date/time value representing the given number of months; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "months()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Months",
                    "short_desc": "The number of months",
                    "desc": "The number of months for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::months(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_WEEKS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_WEEKS,
            "display_name": "weeks",
            "short_desc": "Returns a relative date/time value representing the given number of weeks",
            "desc": "Returns a relative date/time value representing the given number of weeks; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "weeks()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Weeks",
                    "short_desc": "The number of weeks",
                    "desc": "The number of weeks for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::days(dp_eval_arg(rec, exp, 0, tc) * 7);
        },
    },
    DP_FUNC_DAYS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_DAYS,
            "display_name": "days",
            "short_desc": "Returns a relative date/time value representing the given number of days",
            "desc": "Returns a relative date/time value representing the given number of days; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "days()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Days",
                    "short_desc": "The number of days",
                    "desc": "The number of days for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::days(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_HOURS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_HOURS,
            "display_name": "hours",
            "short_desc": "Returns a relative date/time value representing the given number of hours",
            "desc": "Returns a relative date/time value representing the given number of hours; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "hours()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Hours",
                    "short_desc": "The number of hours",
                    "desc": "The number of hours for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::hours(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_MINUTES: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MINUTES,
            "display_name": "minutes",
            "short_desc": "Returns a relative date/time value representing the given number of minutes",
            "desc": "Returns a relative date/time value representing the given number of minutes; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "minutes()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Minutes",
                    "short_desc": "The number of minutes",
                    "desc": "The number of minutes for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::minutes(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_SECONDS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_SECONDS,
            "display_name": "seconds",
            "short_desc": "Returns a relative date/time value representing the given number of seconds",
            "desc": "Returns a relative date/time value representing the given number of seconds; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "seconds()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Seconds",
                    "short_desc": "The number of seconds",
                    "desc": "The number of seconds for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::seconds(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_MILLISECONDS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MILLISECONDS,
            "display_name": "milliseconds",
            "short_desc": "Returns a relative date/time value representing the given number of milliseconds",
            "desc": "Returns a relative date/time value representing the given number of milliseconds; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "milliseconds()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Milliseconds",
                    "short_desc": "The number of milliseconds",
                    "desc": "The number of milliseconds for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::milliseconds(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_MICROSECONDS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_MICROSECONDS,
            "display_name": "microseconds",
            "short_desc": "Returns a relative date/time value representing the given number of microseconds",
            "desc": "Returns a relative date/time value representing the given number of microseconds; "
                "use with the `+` or `-` operators for date arithmetic",
            "symbol": "microseconds()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureIntType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Microseconds",
                    "short_desc": "The number of microseconds",
                    "desc": "The number of microseconds for the duration",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."date",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return Qore::microseconds(dp_eval_arg(rec, exp, 0, tc));
        },
    },

    # --- Date extraction functions ---
    DP_FUNC_GET_YEAR: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_YEAR,
            "display_name": "get_year",
            "short_desc": "Extracts the year component from a date/time value",
            "desc": "Returns the year component from a date/time value as an integer",
            "symbol": "get_year()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the year from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_years(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_GET_MONTH: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_MONTH,
            "display_name": "get_month",
            "short_desc": "Extracts the month component from a date/time value",
            "desc": "Returns the month component from a date/time value as an integer (1-12)",
            "symbol": "get_month()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the month from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_months(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_GET_DAY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_DAY,
            "display_name": "get_day",
            "short_desc": "Extracts the day component from a date/time value",
            "desc": "Returns the day-of-month component from a date/time value as an integer (1-31)",
            "symbol": "get_day()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the day from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_days(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_GET_HOUR: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_HOUR,
            "display_name": "get_hour",
            "short_desc": "Extracts the hour component from a date/time value",
            "desc": "Returns the hour component from a date/time value as an integer (0-23)",
            "symbol": "get_hour()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the hour from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_hours(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_GET_MINUTE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_MINUTE,
            "display_name": "get_minute",
            "short_desc": "Extracts the minute component from a date/time value",
            "desc": "Returns the minute component from a date/time value as an integer (0-59)",
            "symbol": "get_minute()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the minute from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_minutes(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_GET_SECOND: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_GET_SECOND,
            "display_name": "get_second",
            "short_desc": "Extracts the second component from a date/time value",
            "desc": "Returns the second component from a date/time value as an integer (0-59)",
            "symbol": "get_second()",
            "groups": "Date/Time",
            "args": (DataProviderSignatureDateType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Date",
                    "short_desc": "The date/time value",
                    "desc": "The date/time value to extract the second from",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return get_seconds(dp_eval_arg(rec, exp, 0, tc));
        },
    },

    # --- Null handling ---
    DP_OP_IS_NULL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_IS_NULL,
            "display_name": "is null",
            "short_desc": "Returns True if the argument is NOTHING (null)",
            "desc": "Returns `True` if the argument is `NOTHING` (null)",
            "symbol": "isNull",
            "render_template": "$arg[0].isNull()",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to check",
                    "desc": "The value to check for null",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            return !exists val || val === NULL;
        },
    },
    DP_OP_IS_NOT_NULL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_IS_NOT_NULL,
            "display_name": "is not null",
            "short_desc": "Returns True if the argument is not NOTHING (not null)",
            "desc": "Returns `True` if the argument is not `NOTHING` (not null)",
            "symbol": "isNotNull",
            "render_template": "$arg[0].isNotNull()",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to check",
                    "desc": "The value to check for not null",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            return exists val && val !== NULL;
        },
    },
    DP_OP_EXISTS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_EXISTS,
            "display_name": "exists",
            "short_desc": "Returns True if the record has the field with a value",
            "desc": "Returns `True` if the record has the field with a value, and `False` if it does not have it or "
                "its value is `null`; an SQL `NULL` is a value; it is written `exists @field`.  A field whose value "
                "is `null` counts as missing so that a record gives the same result on its own and in a block, where "
                "every record has every field.  A field that a record does not have raises an error "
                "everywhere else, so `exists` is how records of different shapes are told apart: "
                "`exists @type && @type == \"return\"` is `False` for a record without `type`, while "
                "`@type == \"return\"` raises an error for it.\n\n"
                "- `exists @a.b` and `exists @a{b}`: the record has `a`, which is a hash with the key `b`\n"
                "- `exists @a[0]`: the record has `a`, which is a list with an element at that position, or a string "
                "with a character there; a negative position counts from the end\n"
                "- a wildcard (`[*]`, `{*}`), a range, or several positions or keys are not accepted; test each item "
                "with `any` or `all` instead, such as `any exists @id, @orders`\n\n"
                "`isNotNull(@field)` is also `False` for an SQL `NULL`, and needs the record to have the field.  "
                "Databases cannot search with `exists`, as every row has every column: it is evaluated on the "
                "records read",
            "symbol": "exists",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Field",
                    "short_desc": "The field to look for",
                    "desc": "The field to look for: a field reference, such as `@type`, `@order.id`, `@items[0]` or "
                        "`@totals{net}`",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_field_exists(rec, exp.args[0]);
        },
    },
    DP_OP_NOT_IN: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_NOT_IN,
            "display_name": "not in",
            "short_desc": "Returns True if the first argument is not found in the other arguments",
            "desc": "Returns `True` if the first argument is not found in the other arguments, or in the list given "
                "as the only other argument",
            "symbol": "notIn",
            "render_template": "$arg[0] not in ($arg[1])",
            "groups": "Comparison",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "varargs": True,
            "min_args": 2,
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to look for (needle)",
                    "desc": "A value to look for; first value must not be found in the second for the overall "
                        "expression to return `True`",
                    "label_after": "not in",
                },
                <DataProviderArgInfo>{
                    "display_name": "Search source",
                    "short_desc": "The list to search in (haystack)",
                    "desc": "The list to search in (haystack)",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            # DPQL gives "@a not in (1, 2)" as one argument for each value
            return dp_not3(dp_cond_in(rec, exp, tc)) ?? False;
        },
        "condition": *bool sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_not3(dp_cond_in(rec, exp, tc));
        },
    },
    DP_FUNC_COALESCE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_COALESCE,
            "display_name": "coalesce",
            "short_desc": "Returns the first non-NOTHING argument",
            "desc": "Returns the value of the first argument that is not `NOTHING`; returns `NOTHING` if all "
                "arguments are `NOTHING`",
            "symbol": "coalesce()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to check",
                    "desc": "A value to check; the first non-NOTHING value is returned",
                },
            ),
            "varargs": True,
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            foreach auto arg in (exp.args) {
                auto val = AbstractDataProvider::evalGenericExpressionValue(rec, arg, tc);
                if (exists val && val !== NULL) {
                    return val;
                }
            }
            return NOTHING;
        },
    },
    DP_FUNC_NULLIF: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_NULLIF,
            "display_name": "nullif",
            "short_desc": "Returns NOTHING if the two arguments are equal, otherwise the first argument",
            "desc": "Returns `NOTHING` if the two arguments are equal; otherwise returns the first argument",
            "symbol": "nullif()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to return if not equal",
                    "desc": "The value to return if the two arguments are not equal",
                },
                <DataProviderArgInfo>{
                    "display_name": "Compare value",
                    "short_desc": "The value to compare against",
                    "desc": "If this value equals the first argument, NOTHING is returned",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            return dp_nullif(val, dp_eval_arg(rec, exp, 1, tc), tc);
        },
    },

    # --- Math functions ---
    DP_FUNC_ABS: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_ABS,
            "display_name": "abs",
            "short_desc": "Returns the absolute value of a number",
            "desc": "Returns the absolute value of a number",
            "symbol": "abs()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Number",
                    "short_desc": "The number to get the absolute value of",
                    "desc": "The number to get the absolute value of",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_first_arg": True,
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return abs(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_ROUND: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_ROUND,
            "display_name": "round",
            "short_desc": "Rounds a number to the given number of decimal places",
            "desc": "Rounds a number to the given number of decimal places; default precision is 0 "
                "(rounds to nearest integer)",
            "symbol": "round()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType, DataProviderSignatureOptionalIntType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Number",
                    "short_desc": "The number to round",
                    "desc": "The number to round",
                },
                <DataProviderArgInfo>{
                    "display_name": "Precision",
                    "short_desc": "Number of decimal places (default: 0)",
                    "desc": "The number of decimal places to round to; default: `0`",
                    "default_value": 0,
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_first_arg": True,
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto val = dp_eval_arg(rec, exp, 0, tc);
            int prec = dp_eval_arg(rec, exp, 1, tc) ?? 0;
            return round(val, prec);
        },
    },
    DP_FUNC_FLOOR: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_FLOOR,
            "display_name": "floor",
            "short_desc": "Returns the largest integer not greater than the argument",
            "desc": "Returns the largest integer not greater than the argument (rounds down)",
            "symbol": "floor()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Number",
                    "short_desc": "The number to round down",
                    "desc": "The number to round down to the nearest integer",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return int(floor(dp_eval_arg(rec, exp, 0, tc)));
        },
    },
    DP_FUNC_CEIL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_CEIL,
            "display_name": "ceil",
            "short_desc": "Returns the smallest integer not less than the argument",
            "desc": "Returns the smallest integer not less than the argument (rounds up)",
            "symbol": "ceil()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Number",
                    "short_desc": "The number to round up",
                    "desc": "The number to round up to the nearest integer",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return int(ceil(dp_eval_arg(rec, exp, 0, tc)));
        },
    },
    DP_OP_MOD: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "name": DP_OP_MOD,
            "display_name": "modulus (%)",
            "short_desc": "Returns the remainder of dividing the first argument by the second",
            "desc": "Returns the remainder of dividing the first argument by the second (modulus operator); text "
                "holding a number is converted to that number (decimals or out-of-range integers as "
                "arbitrary-precision numbers, non-numeric text raises an error); what a database does with a text "
                "column is the database's own rule",
            "symbol": "%",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureNumberType, DataProviderSignatureNumberType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Dividend",
                    "short_desc": "The value to divide",
                    "desc": "The value to divide (dividend)",
                    "label_after": "%",
                },
                <DataProviderArgInfo>{
                    "display_name": "Divisor",
                    "short_desc": "The divisor",
                    "desc": "The divisor",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
            "return_type_arg_priority": ("number", "float", "int"),
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto arg0 = dp_eval_arg(rec, exp, 0, tc);
            auto arg1 = dp_eval_arg(rec, exp, 1, tc);
            return dp_no_result(tc, (arg0, arg1)) ? NOTHING : dp_mod(arg0, arg1);
        },
    },

    # --- String functions ---
    DP_FUNC_TRIM: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_TRIM,
            "display_name": "trim",
            "short_desc": "Trims whitespace from both sides of a string",
            "desc": "Returns the string with leading and trailing whitespace removed; optionally specify "
                "characters to trim instead of whitespace",
            "symbol": "trim()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to trim",
                    "desc": "The string to trim",
                },
                <DataProviderArgInfo>{
                    "display_name": "Characters",
                    "short_desc": "Characters to trim (default: whitespace)",
                    "desc": "Optional characters to trim instead of whitespace",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            *string chars = dp_eval_arg(rec, exp, 1, tc);
            return trim(str, chars);
        },
    },
    DP_FUNC_LTRIM: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_LTRIM,
            "display_name": "ltrim",
            "short_desc": "Trims whitespace from the left side of a string",
            "desc": "Returns the string with leading whitespace removed; optionally specify "
                "characters to trim instead of whitespace",
            "symbol": "ltrim()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to trim",
                    "desc": "The string to trim from the left",
                },
                <DataProviderArgInfo>{
                    "display_name": "Characters",
                    "short_desc": "Characters to trim (default: whitespace)",
                    "desc": "Optional characters to trim instead of whitespace",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            *string chars = dp_eval_arg(rec, exp, 1, tc);
            return ltrim(str, chars);
        },
    },
    DP_FUNC_RTRIM: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_RTRIM,
            "display_name": "rtrim",
            "short_desc": "Trims whitespace from the right side of a string",
            "desc": "Returns the string with trailing whitespace removed; optionally specify "
                "characters to trim instead of whitespace",
            "symbol": "rtrim()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureOptionalStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String",
                    "short_desc": "The string to trim",
                    "desc": "The string to trim from the right",
                },
                <DataProviderArgInfo>{
                    "display_name": "Characters",
                    "short_desc": "Characters to trim (default: whitespace)",
                    "desc": "Optional characters to trim instead of whitespace",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            *string chars = dp_eval_arg(rec, exp, 1, tc);
            return rtrim(str, chars);
        },
    },
    DP_FUNC_SPLIT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_SPLIT,
            "display_name": "split",
            "short_desc": "Splits a string by a plain separator",
            "desc": "Splits a string by a plain separator string and returns a list of substrings",
            "symbol": "split()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureStringType, DataProviderSignatureStringType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "String to split",
                    "short_desc": "The string to split",
                    "desc": "The string to split",
                },
                <DataProviderArgInfo>{
                    "display_name": "Separator",
                    "short_desc": "The separator string",
                    "desc": "The separator string to split by",
                    "example_value": ",",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            string str = dp_eval_arg(rec, exp, 0, tc);
            string sep = dp_eval_arg(rec, exp, 1, tc);
            return str.split(sep);
        },
    },
    DP_FUNC_CONCAT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "role": ER_All,
            "name": DP_FUNC_CONCAT,
            "display_name": "concat",
            "short_desc": "Concatenates multiple values as strings",
            "desc": "Concatenates all arguments as strings and returns the result",
            "symbol": "concat()",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "A value to concatenate",
                    "desc": "A value to concatenate; all values are converted to strings",
                },
            ),
            "varargs": True,
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            list<auto> values = ();
            map (push values, AbstractDataProvider::evalGenericExpressionValue(rec, $1, tc)), exp.args;
            # in a condition, NULL is a missing value like any other
            return foldl $1 + $2, (map $1 === NULL && tc{DpConditionKey} ? "" : string($1), values);
        },
    },

    # --- Map operators ---
    DP_OP_MAP: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_MAP,
            "display_name": "map",
            "short_desc": "Applies an expression to each element of a list or hash, returning a new list",
            "desc": "Applies the body expression to each element of the source list or hash and returns a new list "
                "of results. Within the body expression, field references (`@field`) resolve against the "
                "current iteration element. Hash sources expose `@key` and `@value`. An optional filter "
                "expression can be provided to skip elements that do not match",
            "symbol": "map",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType,
                DataProviderSignatureOptionalAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Body expression",
                    "short_desc": "Expression applied to each element",
                    "desc": "The expression to apply to each element; field references resolve against the "
                        "current element",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash to iterate over",
                    "desc": "The list or hash to iterate over; each element becomes the context for the body "
                        "expression",
                },
                <DataProviderArgInfo>{
                    "display_name": "Filter expression",
                    "short_desc": "Optional filter condition",
                    "desc": "Optional condition: only the elements for which it is true are kept",
                    "default_value": True,
                },
            ),

            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_map_source(AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[1], tc),
                exp.args[0], exp.args.size() > 2 ? exp.args[2] : NOTHING, tc);
        },
    },
    # --- Wildcard accessors: map written as an accessor ---
    DP_FUNC_LIST_WILDCARD: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_FUNC_LIST_WILDCARD,
            "display_name": "list wildcard ([*])",
            "short_desc": "Applies the accessors after [*] to each item of a list, returning a new list",
            "desc": "Written `source[*]` followed by accessors, such as `@orders[*].id`; it is the `map` operator "
                "written as an accessor: `@orders[*].id` is `map @id, @orders`.  When the accessors do not start "
                "with a field, they apply to the item itself (`@matrix[*][0]`), and a trailing `[*]` gives the "
                "items: the list itself, or the `key`/`value` records of a hash",
            "symbol": "[*]",
            "render_template": "$arg[0][*] $arg[1]",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list to iterate over",
                    "desc": "The list (or hash) whose items the accessors are applied to",
                },
                <DataProviderArgInfo>{
                    "display_name": "Item expression",
                    "short_desc": "The accessors evaluated for each item",
                    "desc": "The expression evaluated for each item, as the body of `map` is",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto source = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], tc);
            return dp_wildcard_item_body(exp.args[1])
                ? dp_wildcard_items(source, exp.args[1], tc)
                : dp_map_source(source, exp.args[1], NOTHING, tc);
        },
    },
    DP_FUNC_HASH_WILDCARD: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_FUNC_HASH_WILDCARD,
            "display_name": "hash wildcard ({*})",
            "short_desc": "Applies the accessors after {*} to each value of a hash, returning a new list",
            "desc": "Written `source{*}` followed by accessors, such as `@prices{*}.amount`; it is the `map` "
                "operator written as an accessor: `@prices{*}.amount` is `map @value.amount, @prices`, and a "
                "trailing `{*}` gives the values of the hash in key order",
            "symbol": "{*}",
            "render_template": "$arg[0]{*} $arg[1]",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The hash to iterate over",
                    "desc": "The hash (or list) whose values the accessors are applied to",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value expression",
                    "short_desc": "The accessors evaluated for each value",
                    "desc": "The expression evaluated for each value, as the body of `map` is; it starts with "
                        "`@value`",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return dp_map_source(AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[0], tc),
                exp.args[1], NOTHING, tc);
        },
    },
    DP_FUNC_WILDCARD_ITEM: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_FUNC_WILDCARD_ITEM,
            "display_name": "wildcard item",
            "short_desc": "The item of the enclosing [*] wildcard",
            "desc": "The item that the accessors after `[*]` are applied to when they do not start with a field; "
                "it is only valid in a list wildcard and is not written in DPQL",
            "symbol": "",
            "groups": "Data Manipulation",
            # only ever made by a list wildcard ([*]), so it is never offered for picking
            "internal": True,
            "args": (),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            if (!rec.hasKey(DpWildcardItemKey)) {
                throw "INVALID-OPERATION", sprintf("%y is the item of a [*] wildcard and cannot be evaluated "
                    "outside of one", DP_FUNC_WILDCARD_ITEM);
            }
            return rec{DpWildcardItemKey};
        },
    },
    DP_OP_SELECT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_SELECT,
            "display_name": "select",
            "short_desc": "Filters a list or hash source with a predicate expression",
            "desc": "Applies the predicate expression to each element of a list or each key/value entry of a hash "
                "and returns the matching source values. List elements that are hashes expose their fields; scalar "
                "list elements expose `@value`. Hash sources expose `@key` and `@value` and return matching "
                "key/value records",
            "symbol": "select",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source to filter",
                    "desc": "The list or hash source to filter",
                },
                <DataProviderArgInfo>{
                    "display_name": "Predicate expression",
                    "short_desc": "Expression evaluated for each source item",
                    "desc": "A condition checked for each item; the items for which it is true are kept",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto source = dp_eval_arg(rec, exp, 0, tc);
            auto predicate = exp.args[1];
            list<auto> result = ();
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            push result, elem;
                        }
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            push result, pair;
                        }
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_SELECT, source);
            }
            return result;
        },
    },
    DP_OP_FIRST: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_FIRST,
            "display_name": "first",
            "short_desc": "Returns the first source item, optionally matching a predicate",
            "desc": "Returns the first item from a list or hash source. With two arguments, the first argument is "
                "a predicate expression and the second is the source. Hash sources return a `key`/`value` record",
            "symbol": "first",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source or predicate expression",
                    "short_desc": "Source for one-argument form, predicate for two-argument form",
                    "desc": "Source for one-argument form, predicate expression for two-argument form",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source to inspect",
                    "desc": "The list or hash source to inspect when a predicate is supplied",
                },
            ),
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            *auto predicate;
            auto source;
            if (exp.args.size() == 1) {
                source = dp_eval_arg(rec, exp, 0, tc);
            } else {
                predicate = exp.args[0];
                source = dp_eval_arg(rec, exp, 1, tc);
            }
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (!exists predicate || dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            return elem;
                        }
                    }
                    return NOTHING;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (!exists predicate
                                || dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            return pair;
                        }
                    }
                    return NOTHING;
            }
            dp_stream_source_error(DP_OP_FIRST, source);
        },
    },
    DP_OP_ANY: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_ANY,
            "display_name": "any",
            "short_desc": "True when the condition is true for at least one item",
            "desc": "Returns True if any source item is truthy. With two arguments, the first argument is a "
                "predicate expression and the second is the source; evaluation short-circuits on the first match",
            "symbol": "any",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source or predicate expression",
                    "short_desc": "Source for one-argument form, predicate for two-argument form",
                    "desc": "Source for one-argument form, predicate expression for two-argument form",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source to inspect",
                    "desc": "The list or hash source to inspect when a predicate is supplied",
                },
            ),
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            *auto predicate;
            auto source;
            if (exp.args.size() == 1) {
                source = dp_eval_arg(rec, exp, 0, tc);
            } else {
                predicate = exp.args[0];
                source = dp_eval_arg(rec, exp, 1, tc);
            }
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (exists predicate) {
                            if (dp_stream_accept(dp_stream_list_record(elem), predicate,
                                    dp_item_context(tc, elem, $#, source.size()))) {
                                return True;
                            }
                        } else if (elem.toBool()) {
                            return True;
                        }
                    }
                    return False;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (exists predicate) {
                            if (dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                                return True;
                            }
                        } else if (pair.value.toBool()) {
                            return True;
                        }
                    }
                    return False;
            }
            dp_stream_source_error(DP_OP_ANY, source);
        },
    },
    DP_OP_ALL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_ALL,
            "display_name": "all",
            "short_desc": "True when the condition is true for every item",
            "desc": "Returns True if the predicate expression evaluates to True for all source items. Empty "
                "sources return True. The first argument is the predicate expression and the second is the source",
            "symbol": "all",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Predicate expression",
                    "short_desc": "Expression evaluated for each source item",
                    "desc": "Expression evaluated for each source item",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source to inspect",
                    "desc": "The list or hash source to inspect",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."bool",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto predicate = exp.args[0];
            auto source = dp_eval_arg(rec, exp, 1, tc);
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (!dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            return False;
                        }
                    }
                    return True;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (!dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            return False;
                        }
                    }
                    return True;
            }
            dp_stream_source_error(DP_OP_ALL, source);
        },
    },
    DP_OP_COUNT: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_COUNT,
            "display_name": "count",
            "short_desc": "Counts source items, optionally matching a predicate",
            "desc": "Counts source items. With two arguments, the first argument is a predicate expression and "
                "the second is the source",
            "symbol": "count",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureOptionalAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Source or predicate expression",
                    "short_desc": "Source for one-argument form, predicate for two-argument form",
                    "desc": "Source for one-argument form, predicate expression for two-argument form",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source to count",
                    "desc": "The list or hash source to count when a predicate is supplied",
                },
            ),
            "min_args": 1,
            "return_type": AbstractDataProviderTypeMap."int",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            *auto predicate;
            auto source;
            if (exp.args.size() == 1) {
                source = dp_eval_arg(rec, exp, 0, tc);
            } else {
                predicate = exp.args[0];
                source = dp_eval_arg(rec, exp, 1, tc);
            }
            int count = 0;
            switch (source.typeCode()) {
                case NT_LIST:
                    if (!exists predicate) {
                        return source.size();
                    }
                    foreach auto elem in (cast<list>(source)) {
                        if (dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            ++count;
                        }
                    }
                    return count;
                case NT_HASH:
                    if (!exists predicate) {
                        return source.size();
                    }
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            ++count;
                        }
                    }
                    return count;
            }
            dp_stream_source_error(DP_OP_COUNT, source);
        },
    },
    DP_OP_TAKE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_TAKE,
            "display_name": "take",
            "short_desc": "Returns the first N source items",
            "desc": "Returns the first N items from a list or hash source. Hash sources return key/value records",
            "symbol": "take",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureIntType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Count",
                    "short_desc": "Number of items to return",
                    "desc": "Number of items to return; must be non-negative",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source",
                    "desc": "The list or hash source",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            int limit = dp_stream_non_negative_count(DP_OP_TAKE, dp_eval_arg(rec, exp, 0, tc));
            auto source = dp_eval_arg(rec, exp, 1, tc);
            list<auto> result = ();
            if (!limit) {
                return result;
            }
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        push result, elem;
                        if (result.size() >= limit) {
                            break;
                        }
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        push result, dp_stream_hash_record(key, source{key});
                        if (result.size() >= limit) {
                            break;
                        }
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_TAKE, source);
            }
            return result;
        },
    },
    DP_OP_DROP: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_DROP,
            "display_name": "drop",
            "short_desc": "Drops the first N source items",
            "desc": "Drops the first N items from a list or hash source and returns the remaining items. Hash "
                "sources return key/value records",
            "symbol": "drop",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureIntType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Count",
                    "short_desc": "Number of items to drop",
                    "desc": "Number of items to drop; must be non-negative",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source",
                    "desc": "The list or hash source",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            int drop_count = dp_stream_non_negative_count(DP_OP_DROP, dp_eval_arg(rec, exp, 0, tc));
            auto source = dp_eval_arg(rec, exp, 1, tc);
            int skipped = 0;
            list<auto> result = ();
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (skipped < drop_count) {
                            ++skipped;
                            continue;
                        }
                        push result, elem;
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        if (skipped < drop_count) {
                            ++skipped;
                            continue;
                        }
                        push result, dp_stream_hash_record(key, source{key});
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_DROP, source);
            }
            return result;
        },
    },
    DP_OP_TAKEWHILE: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_TAKEWHILE,
            "display_name": "takewhile",
            "short_desc": "Gives the items up to the first one for which the condition is false",
            "desc": "Returns items from a list or hash source until the predicate expression first evaluates to "
                "False. Hash sources return key/value records",
            "symbol": "takewhile",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Predicate expression",
                    "short_desc": "Expression evaluated for each source item",
                    "desc": "Expression evaluated for each source item",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source",
                    "desc": "The list or hash source",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto predicate = exp.args[0];
            auto source = dp_eval_arg(rec, exp, 1, tc);
            list<auto> result = ();
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (!dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            break;
                        }
                        push result, elem;
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (!dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            break;
                        }
                        push result, pair;
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_TAKEWHILE, source);
            }
            return result;
        },
    },
    DP_OP_TAKEUNTIL: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_TAKEUNTIL,
            "display_name": "takeuntil",
            "short_desc": "Gives the items up to the first one for which the condition is true",
            "desc": "Returns items from a list or hash source until the predicate expression first evaluates to "
                "True. The matching item is not included. Hash sources return key/value records",
            "symbol": "takeuntil",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Predicate expression",
                    "short_desc": "Expression evaluated for each source item",
                    "desc": "Expression evaluated for each source item",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash source",
                    "desc": "The list or hash source",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."list",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto predicate = exp.args[0];
            auto source = dp_eval_arg(rec, exp, 1, tc);
            list<auto> result = ();
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        if (dp_stream_accept(dp_stream_list_record(elem), predicate,
                                dp_item_context(tc, elem, $#, source.size()))) {
                            break;
                        }
                        push result, elem;
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> pair = dp_stream_hash_record(key, source{key});
                        if (dp_stream_accept(pair, predicate, dp_item_context(tc, pair, $#, source.size()))) {
                            break;
                        }
                        push result, pair;
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_TAKEUNTIL, source);
            }
            return result;
        },
    },
    DP_OP_HASH_MAP: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Operator,
            "role": ER_All,
            "name": DP_OP_HASH_MAP,
            "display_name": "hash_map",
            "short_desc": "Maps a list or hash to a hash by applying key and value expressions to each element",
            "desc": "Applies key and value expressions to each element of the source list or hash and returns a hash. "
                "Within the expressions, field references (`@field`) resolve against the current iteration "
                "element. Hash sources expose `@key` and `@value`. An optional filter expression can be "
                "provided to skip elements that do not match",
            "symbol": "hash_map",
            "render_template": "$symbol $args",
            "groups": "Data Manipulation",
            "args": (DataProviderSignatureAnyType, DataProviderSignatureAnyType,
                DataProviderSignatureAnyType, DataProviderSignatureOptionalAnyType),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Key expression",
                    "short_desc": "Expression for the hash key",
                    "desc": "The expression that produces the hash key for each element; field references resolve "
                        "against the current element",
                },
                <DataProviderArgInfo>{
                    "display_name": "Value expression",
                    "short_desc": "Expression for the hash value",
                    "desc": "The expression that produces the hash value for each element; field references resolve "
                        "against the current element",
                },
                <DataProviderArgInfo>{
                    "display_name": "Source",
                    "short_desc": "The list or hash to iterate over",
                    "desc": "The list or hash to iterate over; each element becomes the context for the expressions",
                },
                <DataProviderArgInfo>{
                    "display_name": "Filter expression",
                    "short_desc": "Optional filter condition",
                    "desc": "Optional condition: only the elements for which it is true are kept",
                    "default_value": True,
                },
            ),

            "return_type": AbstractDataProviderTypeMap."hash",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto key_expr = exp.args[0];
            auto val_expr = exp.args[1];
            auto source = AbstractDataProvider::evalGenericExpressionValue(rec, exp.args[2], tc);
            *auto filter = exp.args.size() > 3 ? exp.args[3] : NOTHING;
            hash<auto> result = {};
            switch (source.typeCode()) {
                case NT_LIST:
                    foreach auto elem in (cast<list>(source)) {
                        hash<auto> iter_rec = dp_stream_list_record(elem);
                        hash<auto> item_tc = dp_item_context(tc, elem, $#, source.size());
                        if (!dp_stream_accept(iter_rec, filter, item_tc)) {
                            continue;
                        }
                        auto k = AbstractDataProvider::evalGenericExpressionValue(iter_rec, key_expr, item_tc);
                        auto v = AbstractDataProvider::evalGenericExpressionValue(iter_rec, val_expr, item_tc);
                        result{k} = v;
                    }
                    break;
                case NT_HASH:
                    foreach string key in (cast<hash>(source).keys()) {
                        hash<auto> iter_rec = dp_stream_hash_record(key, source{key});
                        hash<auto> item_tc = dp_item_context(tc, iter_rec, $#, source.size());
                        if (!dp_stream_accept(iter_rec, filter, item_tc)) {
                            continue;
                        }
                        auto k = AbstractDataProvider::evalGenericExpressionValue(iter_rec, key_expr, item_tc);
                        auto v = AbstractDataProvider::evalGenericExpressionValue(iter_rec, val_expr, item_tc);
                        result{k} = v;
                    }
                    break;
                default:
                    dp_stream_source_error(DP_OP_HASH_MAP, source);
            }
            return result;
        },
    },
};

# --- Module-conditional expression implementations (YAML) ---
#! YAML serialization expression implementations
/** @since DataProvider 3.3
*/
public const hash<auto> YamlExpressionImplementations = {
    DP_FUNC_MAKE_YAML: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_MAKE_YAML,
            "display_name": "make_yaml",
            "short_desc": "Serializes a value to a YAML string",
            "desc": "Serializes a value to a YAML string",
            "symbol": "make_yaml()",
            "groups": "Serialization",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to serialize",
                    "desc": "The value to serialize to YAML",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return make_yaml(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_PARSE_YAML: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_YAML,
            "display_name": "parse_yaml",
            "short_desc": "Deserializes a YAML string",
            "desc": "Deserializes a YAML string to data",
            "symbol": "parse_yaml()",
            "groups": "Serialization",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "YAML string",
                    "short_desc": "The YAML string to parse",
                    "desc": "The YAML string to deserialize",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            auto text = dp_eval_arg(rec, exp, 0, tc);
            if (text.typeCode() != NT_STRING) {
                return parse_yaml(text);
            }
            # the string can come from any data source
            return parse_yaml(text, yaml_peer_parse_options(text.size()));
        },
    },
};

# --- Module-conditional expression implementations (JSON) ---
#! JSON serialization expression implementations
/** @since DataProvider 3.3
*/
public const hash<auto> JsonExpressionImplementations = {
    DP_FUNC_MAKE_JSON: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_MAKE_JSON,
            "display_name": "make_json",
            "short_desc": "Serializes a value to a JSON string",
            "desc": "Serializes a value to a JSON string",
            "symbol": "make_json()",
            "groups": "Serialization",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to serialize",
                    "desc": "The value to serialize to JSON",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return make_json(dp_eval_arg(rec, exp, 0, tc));
        },
    },
    DP_FUNC_PARSE_JSON: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_JSON,
            "display_name": "parse_json",
            "short_desc": "Deserializes a JSON string",
            "desc": "Deserializes a JSON string to data",
            "symbol": "parse_json()",
            "groups": "Serialization",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "JSON string",
                    "short_desc": "The JSON string to parse",
                    "desc": "The JSON string to deserialize",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."any",
        },
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_json(dp_eval_arg(rec, exp, 0, tc));
        },
    },
};

# --- Module-conditional expression implementations (XML) ---
# Catalog extraction includes XML metadata even on a host without the optional XML module.
const hash<auto> DpXmlExpressionDefinitions = {
    DP_FUNC_MAKE_XML: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_MAKE_XML,
            "display_name": "make_xml",
            "short_desc": "Serializes a value to an XML string",
            "desc": "Serializes a value to an XML string",
            "symbol": "make_xml()",
            "groups": "Serialization",
            "args": (DataProviderSignatureAnyType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "Value",
                    "short_desc": "The value to serialize",
                    "desc": "The value to serialize to XML",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."string",
        },
%ifndef NoXml
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return make_xml(dp_eval_arg(rec, exp, 0, tc));
        },
%endif
    },
    DP_FUNC_PARSE_XML: {
        "exp": <DataProviderExpressionInfo>{
            "type": DET_Function,
            "name": DP_FUNC_PARSE_XML,
            "display_name": "parse_xml",
            "short_desc": "Deserializes an XML string",
            "desc": "Deserializes an XML string to data",
            "symbol": "parse_xml()",
            "groups": "Serialization",
            "args": (DataProviderSignatureStringType,),
            "arg_info": (
                <DataProviderArgInfo>{
                    "display_name": "XML string",
                    "short_desc": "The XML string to parse",
                    "desc": "The XML string to deserialize",
                },
            ),
            "return_type": AbstractDataProviderTypeMap."hash",
        },
%ifndef NoXml
        "impl": auto sub (hash<auto> rec, hash<DataProviderExpression> exp, *hash<auto> tc) {
            return parse_xml(dp_eval_arg(rec, exp, 0, tc));
        },
%endif
    },
};

%ifndef NoXml
#! XML serialization expression implementations
/** @since DataProvider 3.3
*/
public const hash<auto> XmlExpressionImplementations = DpXmlExpressionDefinitions;
%endif

} # namespace DataProvider
