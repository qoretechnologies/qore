/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreProtobufSchema.cpp QoreProtobufSchema implementation */
/*
    Qore protobuf module

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#include "protobuf-module.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "QoreProtobufSchema.h"
#include "ProtobufHelper.h"
#include "ProtobufLibraryGuard.h"

#include <google/protobuf/text_format.h>
#include <google/protobuf/any.pb.h>
#include <google/protobuf/duration.pb.h>
#include <google/protobuf/field_mask.pb.h>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>
#include <google/protobuf/struct.pb.h>
#include <google/protobuf/timestamp.pb.h>
#include <google/protobuf/util/json_util.h>
#include <google/protobuf/wrappers.pb.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <unordered_set>

//! checks a string from a schema definition hash that protobuf takes as a NUL-terminated string
/** a name, type or label with a NUL character would be cut at the NUL character, and name something else than the
    string

    @return 0 if the string has no NUL character, -1 if it has one and an exception was raised
*/
static int check_definition_string(const QoreString& str, const char* what, const char* what_plural,
        ExceptionSink* xsink) {
    return q_check_no_nul(str.c_str(), str.size(), what, what_plural, "PROTOBUF-SCHEMA-ERROR", xsink);
}

//! The maximum nesting depth of the blocks in a schema text
/** The parsers of protobuf call themselves for each nested block and have no limit of their own when they read a schema
    text: protobuf checks the nesting of messages only when it has parsed the text (qore#9716)
*/
static constexpr unsigned MaxTextDepth = 100;

//! The maximum number of parts of a package name, and of the names of a statement in a schema text together
/** protobuf calls itself for each part of a package name when it builds descriptors (qore#9716).  protobuf 3.21 itself
    refuses a package name with more than 101 parts
*/
static constexpr unsigned MaxNameParts = 100;

//! The maximum number of ranges of reserved and extension numbers of one type
/** protobuf compares each range with all others of the type
*/
static constexpr int MaxNumberRanges = 10000;

//! The maximum size of the copies that protobuf makes of the options of extension ranges in a schema text
/** The parser gives each range in a statement a copy of the options of the statement; without a limit, the memory that
    it needs grows with the square of the size of the text (qore#9716).  The text of the options counts twice, as the
    parser stores a value in braces with a space between its tokens
*/
static constexpr uint64_t MaxRangeOptionSize = 64 * 1024 * 1024;

//! The size of an option or of a part of its name that is counted for these copies besides its text
/** The parser copies an UninterpretedOption with its name and value, and the source location of each part of it.
    Measured on x86_64, for an option of a type that is not in another one: up to 1800 bytes with protobuf 3.21 and
    2850 with 33.5
*/
static constexpr uint64_t RangeOptionOverhead = 3072;

//! The size that is counted in addition for each block around the statement
/** Each source location has the path of its element.  Measured on x86_64: up to 50 bytes with protobuf 3.21 and 100
    with 33.5
*/
static constexpr uint64_t RangeOptionLevelOverhead = 128;

//! The maximum number of these comparisons, and of those of fields, enum values and extensions with ranges, in a schema
static constexpr double MaxRangeChecks = 200000000;

//! The maximum work for the errors of repeated field numbers and enum values in a schema
/** For each field or enum value whose number an earlier one has, some releases of protobuf collect the numbers of all
    fields and ranges of the type, or of all values of the enum, to propose another number (qore#9716).  The unit is
    one of these numbers: about 45 to 90 ns for fields with protobuf 37.1, and for enum values with protobuf 33.5, on
    x86_64, so less than 1 s in all; protobuf reports the errors of a schema with less work, with their positions
*/
static constexpr double MaxRepeatedNumberWork = 10000000;

//! The size of the paths of all google.protobuf.FieldMask values of a JSON text that is always allowed, in bytes
static constexpr size_t FieldMaskReserve = 16 * 1024 * 1024;

//! The size of these paths that is allowed for each byte of the text in addition
static constexpr size_t FieldMaskFactor = 8;

//! The number of open objects in a JSON text that protobuf allows; it does not count arrays
static constexpr size_t MaxJsonObjects = 100;

//! The maximum size of all serialized descriptors of a schema; one binary value can be in the list many times
static constexpr size_t MaxDescriptorSize = 100000000;

//! The stack that protobuf may need to parse a schema and to build its descriptors
/** This holds only with the limits above: a text with \ref MaxTextDepth levels needs up to 113 KB with protobuf 3.21
    (measured on aarch64), more than the stack guard of Qore, which is all that q_check_stack() leaves
*/
static constexpr size_t ParserStackReserve = 256 * 1024;

//! The stack that protobuf may need for one file in a chain of public imports
/** protobuf calls itself for each file in such a chain when it builds a file that imports the first one, also if all
    files of the chain were built before (qore#9716); 64 bytes with protobuf 3.21 on x86_64 and aarch64
*/
static constexpr size_t PublicImportStack = 256;

//! The stack that protobuf may need for one type when it creates the prototypes of types that contain each other
/** about 400 bytes with protobuf 3.21 on x86_64
*/
static constexpr size_t PrototypeStack = 1024;

//! The stack that is needed besides \ref PrototypeStack
static constexpr size_t PrototypeStackReserve = 64 * 1024;

//! The stack that protobuf may need to read or write a message
/** For ProtobufHelper::MaxNesting levels; protobuf 3.21 needs up to 1.5 KB for a level when it writes JSON (built
    without optimization on aarch64), more in all than the stack guard of Qore, which is all that q_check_stack() leaves
*/
static constexpr size_t MessageStackReserve = 256 * 1024;

//! The stack that protobuf may need in addition to convert google.protobuf.Any values from or to JSON
/** protobuf counts the levels in each value from 0; QoreProtobufSchema::prepareJson() limits the number of values
    in each other, but not the levels of a message in the innermost one, which protobuf limits to 100
*/
static constexpr size_t AnyStackReserve = 256 * 1024;

//! Checks that the thread's stack has room for protobuf
/** @param need the number of bytes needed
    @param what what needs them, for the exception
    @param xsink a \c STACK-LIMIT-EXCEEDED exception is raised here if there is less

    @return 0 for OK, -1 if an exception was raised
*/
static int check_stack_for(size_t need, const char* what, ExceptionSink* xsink) {
    if (q_check_stack(xsink)) {
        return -1;
    }
    // 0 if Qore was built without stack management; otherwise q_check_stack() has refused an exhausted stack
    size_t remaining = q_thread_stack_remaining();
    if (remaining && remaining < need) {
        xsink->raiseException("STACK-LIMIT-EXCEEDED", "%zu bytes are left on this thread's stack; %s needs %zu bytes",
            remaining, what, need);
        return -1;
    }
    return 0;
}

//! Checks that the thread's stack has room for protobuf to read or write a message
static int check_message_stack(ExceptionSink* xsink) {
    return check_stack_for(MessageStackReserve, "converting a protobuf message", xsink);
}

//! Checks that the thread's stack has room for the parsers of protobuf
/** @param files the number of files of the schema; no chain of public imports is longer
    @param xsink a \c STACK-LIMIT-EXCEEDED exception is raised here if there is not enough

    @return 0 for OK, -1 if an exception was raised
*/
static int check_parser_stack(size_t files, ExceptionSink* xsink) {
    return check_stack_for(ParserStackReserve + files * PublicImportStack, "creating a protobuf schema", xsink);
}

//! The maximum size of the full names of all elements of a schema; protobuf stores the full name of each element
static constexpr size_t MaxFullNameSize = 100000000;

//! The maximum time that looking up the names in a schema can take, as estimated by get_lookup_size()
static constexpr size_t MaxLookupSize = 20000000000;

static constexpr char LookupError[] = "looking up the names in the schema would take too long: there are too many "
    "long names, or names with many parts";

//! The maximum work that protobuf can have with the imports of all files together, see SchemaImports
/** The unit is the comparison of the package of one imported file with a name, about 12 ns
*/
static constexpr size_t MaxImportChecks = 200000000;

//! The work to add one file to the set of all files that a file imports, in the same unit
static constexpr size_t ImportSetCost = 10;

static constexpr char ImportError[] = "looking up the names in the schema would take too long: there are too many "
    "files with many imports, or names in such files";

static constexpr char RangeError[] = "checking the numbers in the schema would take too long: there are too many "
    "ranges of reserved or extension numbers";

//! Returns the number of periods in a name
static size_t count_dots(const std::string& name) {
    return static_cast<size_t>(std::count(name.begin(), name.end(), '.'));
}

//! Estimates the time that protobuf needs to look up a name: the bytes that it copies and compares, and more
/** protobuf looks for the name in each scope around the element, and before v22 for each prefix of each of these names.
    An additional number of parts stands for the work that does not depend on the parts.

    @param name the name; it starts with a period if it is a full name
    @param scope_size the size of the full name of the element that has the name
    @param scope_dots the number of periods in this full name
*/
static size_t get_lookup_size(const std::string& name, size_t scope_size, size_t scope_dots) {
    size_t size = name.size();
    size_t parts = count_dots(name) + 10;
    if (name.empty() || name[0] != '.') {
        size += scope_size;
        parts += scope_dots;
    }
    // the size has less than 32 bits, so the result cannot overflow; this many parts exceed the limit in any case
    parts = std::min(parts, static_cast<size_t>(50000));
    return size * parts * parts;
}

//! The work that protobuf can have with the imports of the files of a schema
/** For each file, protobuf makes a set of the files that it imports, with the public imports of these files.  It
    compares the package of each file in the set with the name of a scope if it finds the name of a package there that
    was defined first in a file that is not in the set (IsInPackage() in FindSymbol() in descriptor.cc).

    The files are added in any order, and protobuf builds a file only when all files that it imports were added, so the
    sums over the files that were added are compared with the limit.  All public imports of the schema are counted for
    each file, as it is not known which ones a file has until all files were added.
*/
class SchemaImports {
public:
    //! Starts a file; the names that are added then are those of this file
    DLLLOCAL void addFile(const google::protobuf::FileDescriptorProto& file) {
        direct = static_cast<double>(file.dependency_size());
        // protobuf 32 and later
        static const google::protobuf::FieldDescriptor* option_dependency
            = google::protobuf::FileDescriptorProto::descriptor()->FindFieldByName("option_dependency");
        if (option_dependency) {
            direct += file.GetReflection()->FieldSize(file, option_dependency);
        }
        // a file without imports has nothing to look through
        if (direct) {
            ++files;
        }
        all_direct += direct;
        all_public += file.public_dependency_size();
        const std::string& package = file.package();
        for (size_t pos = 0; pos <= package.size();) {
            const size_t end = std::min(package.find('.', pos), package.size());
            const std::string part = package.substr(pos, end - pos);
            pos = end + 1;
            if (packages.insert(part).second) {
                auto i = unknown.find(part);
                if (i != unknown.end()) {
                    found += i->second;
                    unknown.erase(i);
                }
            }
        }
    }

    //! Adds a name that protobuf looks up
    /** protobuf can find a package for the first part of the name in each scope around the element, and for the whole
        name.  The name can be that of a package only if this part is a part of the name of a package.

        @param name the name; it starts with a period if it is a full name
        @param scopes the highest number of scopes where protobuf can look for it, see count_scopes()
    */
    DLLLOCAL void addName(const std::string& name, size_t scopes) {
        // there is nothing to look through
        if (!direct) {
            return;
        }
        const bool full = !name.empty() && name[0] == '.';
        const std::string part = full ? name.substr(name.rfind('.') + 1) : name.substr(0, name.find('.'));
        (packages.count(part) ? found : unknown[part]).add(full ? 1 : scopes, direct);
    }

    //! Returns true if the files that were added do not need too much work
    DLLLOCAL bool check() const {
        return (all_direct + files * all_public) * ImportSetCost + found.get(all_public)
            <= static_cast<double>(MaxImportChecks);
    }

private:
    // floating-point numbers, as the products can be too large for an integer
    struct Sum {
        //! the number of times that protobuf can look through all imports of a file that has imports
        double count = 0;
        //! these numbers multiplied with the number of direct imports of each file
        double direct = 0;

        DLLLOCAL void add(double n, double direct_imports) {
            if (direct_imports) {
                count += n;
                direct += n * direct_imports;
            }
        }

        DLLLOCAL Sum& operator+=(const Sum& other) {
            count += other.count;
            direct += other.direct;
            return *this;
        }

        DLLLOCAL double get(double public_imports) const {
            return direct + count * public_imports;
        }
    };

    //! the number of files with imports, of their imports, and of their public imports
    double files = 0;
    double all_direct = 0;
    double all_public = 0;
    //! the number of imports of the current file
    double direct = 0;
    //! the names that can be the name of a package
    Sum found;
    //! the parts of the names of all packages, with those of the library, whose files the schema can use
    std::unordered_set<std::string> packages {"google", "protobuf", "compiler", "pb"};
    //! the names whose part is not one of these, by this part
    std::unordered_map<std::string, Sum> unknown;
};

//! Returns the highest number of scopes where protobuf can look for a name in an element, and one for the whole name
/** @param dots the number of periods in the full name of the element
*/
static size_t count_scopes(size_t dots) {
    return dots + 3;
}

//! What is known of the files of a schema before protobuf builds them
struct SchemaContents {
    //! the size of the full names of all elements
    size_t full_name_size = 0;
    //! the time that protobuf needs to look up the names of types and extensions, see get_lookup_size()
    size_t lookup_size = 0;
    //! the work that protobuf can have with the imports of the files
    SchemaImports imports;
    //! the number of comparisons with the ranges of reserved and extension numbers of the types, see check_ranges()
    double range_checks = 0;
    //! the work for the errors of repeated field numbers and enum values, see check_numbers()
    double repeated_numbers = 0;
    //! the highest number of ranges of extension numbers of a type
    double max_extension_ranges = 0;
    //! the number of extensions: protobuf compares the number of each one with the ranges of the type that it extends
    double extensions = 0;
    //! there can be groups: fields with the type "group", or files of an edition
    bool groups = false;
    //! the names of the types that are marked as the entry of a map field, without the names around them
    std::unordered_set<std::string> entry_names;
    //! the names of the types of groups that are not defined beside the group
    std::unordered_set<std::string> group_names;
};

static constexpr char MapEntryError[] = "the option 'map_entry' is set explicitly; map fields must be defined with "
    "map<key type, value type>";

//! Returns the part of a name after the last period
static std::string get_last_part(const std::string& name) {
    return name.substr(name.rfind('.') + 1);
}

//! Returns true if a type that is marked as a map entry is one that the compiler of protobuf makes for a map field
/** @param type the type; the fields that use it are checked by \ref check_map_entries()
*/
static bool is_map_entry(const google::protobuf::DescriptorProto& type) {
    if (type.field_size() != 2 || type.nested_type_size() || type.enum_type_size() || type.extension_size()
            || type.extension_range_size() || type.oneof_decl_size()) {
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        const google::protobuf::FieldDescriptorProto& field = type.field(i);
        if (field.name() != (i ? "value" : "key") || field.number() != i + 1
                || field.label() != google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL
                || field.type() == google::protobuf::FieldDescriptorProto::TYPE_GROUP) {
            return false;
        }
    }
    return true;
}

//! Finds an element by its name in a scope in the same way as protobuf: in the scope itself first, and then around it
/** The function is not called for a name that no element can have, see ProtobufHelper::isNoSymbol()

    @param name the name; it starts with a period if it is a full name
    @param scope the full name of an element in the scope
    @param find returns the element with a full name, or nullptr

    @return the element, or nullptr.  protobuf finds the same element or none, as it does not go on if an inner scope
    has an element with the first part of the name
*/
template <typename F>
static auto find_in_scope(const std::string& name, std::string scope, F find) -> decltype(find(name)) {
    auto find_name = [&find](const std::string& full_name) -> decltype(find(name)) {
        return ProtobufHelper::isNoSymbol(full_name) ? nullptr : find(full_name);
    };
    if (!name.empty() && name[0] == '.') {
        return find_name(name.substr(1));
    }
    for (size_t pos = scope.rfind('.'); pos != std::string::npos; pos = scope.rfind('.')) {
        scope.erase(pos + 1);
        if (auto rv = find_name(scope + name)) {
            return rv;
        }
        scope.erase(pos);
    }
    return find_name(name);
}

//! Checks the map entries and groups of a file or type; returns false if protobuf's compiler does not make such ones
/** protobuf ends the process, or never ends, if a group has a type that is marked as a map entry

    @param types the types that are defined in the file or type
    @param extensions the extensions that are defined in it
    @param type the type, or nullptr for a file
    @param scope the full name of the type, or the package
    @param contents the names of map entries and groups are added here
*/
static bool check_map_entries(
        const google::protobuf::RepeatedPtrField<google::protobuf::DescriptorProto>& types,
        const google::protobuf::RepeatedPtrField<google::protobuf::FieldDescriptorProto>& extensions,
        const google::protobuf::DescriptorProto* type, const std::string& scope, SchemaContents& contents) {
    auto is_group = [](const google::protobuf::FieldDescriptorProto& field) {
        return field.has_type() && field.type() == google::protobuf::FieldDescriptorProto::TYPE_GROUP;
    };
    const bool groups = std::any_of(extensions.begin(), extensions.end(), is_group)
        || (type && std::any_of(type->field().begin(), type->field().end(), is_group));
    if (!groups && std::none_of(types.begin(), types.end(), [](const google::protobuf::DescriptorProto& t) {
        return t.has_options() && t.options().map_entry();
    })) {
        return true;
    }
    const std::string prefix = "." + (scope.empty() ? scope : scope + ".");
    // Returns the name of a type if it is given as a name in this scope, or an empty string; the parser gives only the
    // name of the type of a map field, and a built schema has full names
    auto get_own_name = [&prefix](const std::string& name) {
        if (name.compare(0, prefix.size(), prefix)) {
            return name.find('.') == std::string::npos ? name : std::string();
        }
        return name.find('.', prefix.size()) == std::string::npos ? name.substr(prefix.size()) : std::string();
    };
    std::unordered_set<std::string> plain;
    // the map entries, and whether a map field has the type
    std::unordered_map<std::string, bool> entries;
    for (const google::protobuf::DescriptorProto& t : types) {
        if (!t.options().map_entry()) {
            if (groups) {
                plain.insert(t.name());
            }
            continue;
        }
        if (!type || !is_map_entry(t)) {
            return false;
        }
        contents.entry_names.insert(t.name());
        entries.emplace(t.name(), false);
    }
    if (!entries.empty()) {
        for (const google::protobuf::FieldDescriptorProto& field : type->field()) {
            auto i = entries.find(get_own_name(field.type_name()));
            if (i == entries.end()) {
                continue;
            }
            // the parser does not set the type of a field that has the name of a type
            if (field.label() != google::protobuf::FieldDescriptorProto::LABEL_REPEATED
                    || (field.has_type() && field.type() != google::protobuf::FieldDescriptorProto::TYPE_MESSAGE)) {
                return false;
            }
            i->second = true;
        }
        if (std::any_of(entries.begin(), entries.end(), [](const auto& i) { return !i.second; })) {
            return false;
        }
    }
    if (!groups) {
        return true;
    }
    auto add_group = [&](const google::protobuf::FieldDescriptorProto& field) {
        // the schema is refused later if the limit is exceeded, see SchemaChecker
        if (!is_group(field) || contents.lookup_size > MaxLookupSize) {
            return;
        }
        const std::string name = get_last_part(field.type_name());
        // the type of a group is defined beside the group
        if (!plain.count(name) || get_own_name(field.type_name()) != name) {
            contents.group_names.insert(name);
            const std::string field_name = scope + "." + field.name();
            contents.lookup_size += get_lookup_size(field.type_name(), field_name.size(), count_dots(field_name));
            if (contents.lookup_size > MaxLookupSize) {
                return;
            }
            // the files of the list can use the types of the library, which are not in the list
            const google::protobuf::Descriptor* own = find_in_scope(field.type_name(), field_name,
                [](const std::string& full_name) {
                    return google::protobuf::DescriptorPool::generated_pool()->FindMessageTypeByName(full_name);
                });
            if (own && own->options().map_entry()) {
                contents.entry_names.insert(name);
            }
        }
    };
    std::for_each(extensions.begin(), extensions.end(), add_group);
    if (type) {
        std::for_each(type->field().begin(), type->field().end(), add_group);
    }
    return true;
}

//! Returns true if a name has more than \ref MaxNameParts parts
static bool has_too_many_parts(const char* name, size_t size) {
    return static_cast<size_t>(std::count(name, name + size, '.')) >= MaxNameParts;
}

//! Returns true if a list of errors has the maximum number of errors; the text of another one is not needed then
static bool check_error_limit(std::vector<std::string>& errors) {
    static constexpr size_t MaxErrors = 100;

    if (errors.size() < MaxErrors) {
        return false;
    }
    if (errors.size() == MaxErrors) {
        errors.push_back("(more errors were not recorded)");
    }
    return true;
}

//! Shortens a text for an error message
static void limit_text(std::string& text, size_t size) {
    if (text.size() <= size) {
        return;
    }
    // do not cut a UTF-8 character
    while (size && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80) {
        --size;
    }
    text.resize(size);
    text += "...";
    text.shrink_to_fit();
}

//! Adds an error to a list of errors, whose size is limited
/** the names in an error can be long, and there can be an error for each element of a schema
*/
static void add_schema_error(std::vector<std::string>& errors, std::string&& error) {
    static constexpr size_t MaxErrorSize = 10000;

    if (check_error_limit(errors)) {
        return;
    }
    limit_text(error, MaxErrorSize);
    errors.push_back(std::move(error));
}

//! The characters that SchemaTextNesting looks at
struct SpecialChars {
    bool is[256] = {};

    constexpr SpecialChars() {
        for (const char c : {'{', '<', '[', '}', '>', ']', ';', '=', ':', ',', '.', '"', '\'', '/'}) {
            is[static_cast<unsigned char>(c)] = true;
        }
    }
};

static constexpr SpecialChars Special {};

//! Finds the nesting depth of the blocks and the number of parts of the names in a schema text without parsing it
/** Strings and comments end where the tokenizer of protobuf ends them, also when they are invalid, as it goes on after
    an error.  Each kind of bracket is counted by itself: with one count for all, a closing bracket of another kind,
    which the parser skips as an error, would hide a level.  The parts of all names between two of the characters that
    end a name are counted together: there can be whitespace, comments and parentheses in the name of an option.

    The size of the options of extension ranges is checked here as well, as the parser copies them (see
    \ref MaxRangeOptionSize)
*/
class SchemaTextNesting {
public:
    //! Returns an error message if the text has too many levels, a name with too many parts, or options of too many
    //! extension ranges, or an empty string
    /** @param text the text
        @param size the size of the text in bytes
    */
    DLLLOCAL static std::string check(const char* text, size_t size) {
        unsigned braces = 0;
        unsigned angles = 0;
        unsigned squares = 0;
        unsigned dots = 0;
        const char* end = text + size;
        RangeOptions ranges(text);
        for (const char* p = text; p < end; ++p) {
            // most characters mean nothing here
            if (!Special.is[static_cast<unsigned char>(*p)]) {
                continue;
            }
            switch (*p) {
                case '{': ranges.startStatement(p + 1); ++braces; dots = 0; break;
                case '<': ++angles; dots = 0; break;
                case '[': ranges.open(p, end, braces); ++squares; dots = 0; break;
                case '}': ranges.closeBlock(p, braces); close(braces); dots = 0; break;
                case '>': close(angles); dots = 0; break;
                case ']':
                    if (!ranges.close(p, braces)) {
                        return ranges.getError();
                    }
                    close(squares);
                    dots = 0;
                    break;
                case ';': ranges.endStatement(p, braces); dots = 0; break;
                case '=': ranges.addPart(); dots = 0; break;
                case ':': dots = 0; break;
                case ',': ranges.addComma(); dots = 0; break;
                case '.': ranges.addPart(); ++dots; break;
                case '"':
                case '\'': p = skipString(p, end); dots = 0; break;
                case '/':
                    if (p + 1 < end) {
                        if (p[1] == '/') {
                            p = skipLine(p, end);
                        } else if (p[1] == '*') {
                            p = skipBlockComment(p, end);
                        }
                    }
                    break;
                default: break;
            }
            if (braces + angles + squares > MaxTextDepth) {
                return "blocks are nested more than " + std::to_string(MaxTextDepth) + " levels deep";
            }
            if (dots >= MaxNameParts) {
                return "a name has more than " + std::to_string(MaxNameParts) + " parts";
            }
        }
        return {};
    }

private:
    //! Finds the options of extension ranges and adds up the size of the copies that protobuf makes of them
    /** A statement starts at the start of the text and after each brace and semicolon, also after an error, as the
        parser skips the rest of a statement up to one of them.  The parser makes the copies when it has read the
        closing bracket of the options, so an error in them or in the rest of the text does not avoid the copies.

        Options that an error ends without a closing bracket can stay open here, so there can be options in each block
        at the same time: those in a block do not depend on the ones that are open around it.
    */
    class RangeOptions {
    public:
        DLLLOCAL RangeOptions(const char* text) : statement(text) {
        }

        DLLLOCAL void startStatement(const char* p) {
            statement = p;
            commas = 0;
        }

        DLLLOCAL void addComma() {
            ++commas;
        }

        //! An equals sign or a dot: an option or a part of its name
        DLLLOCAL void addPart() {
            ++parts;
        }

        //! A semicolon ends the options if it is not in a value in braces: this is an error there
        DLLLOCAL void endStatement(const char* p, unsigned braces) {
            blocks[braces].options = nullptr;
            startStatement(p + 1);
        }

        //! A closing brace; \a braces is the number of open ones before it
        DLLLOCAL void closeBlock(const char* p, unsigned braces) {
            blocks[braces].options = nullptr;
            startStatement(p + 1);
        }

        //! An opening bracket: starts the options if the statement is one with extension ranges
        DLLLOCAL void open(const char* p, const char* end, unsigned braces) {
            // only the first bracket of a statement can start them
            if (!statement) {
                return;
            }
            if (isExtensions(statement, p, end)) {
                blocks[braces] = {p, commas + 1, parts};
            }
            statement = nullptr;
        }

        //! A closing bracket; returns false if the options that end here have too many copies
        DLLLOCAL bool close(const char* p, unsigned braces) {
            Options& block = blocks[braces];
            if (!block.options) {
                return true;
            }
            if (block.count > static_cast<size_t>(MaxNumberRanges)) {
                too_many = true;
                return false;
            }
            // the first range has the options that were read, and the others have copies; this cannot overflow, as the
            // number of ranges is limited and protobuf does not take a text of 2 GiB
            size += (block.count - 1) * (2 * static_cast<uint64_t>(p - block.options)
                + (parts - block.parts) * (RangeOptionOverhead + braces * RangeOptionLevelOverhead));
            block.options = nullptr;
            return size <= MaxRangeOptionSize;
        }

        DLLLOCAL std::string getError() const {
            return too_many
                ? "a type has more than " + std::to_string(MaxNumberRanges) + " ranges of reserved or extension numbers"
                : "the options of extension ranges are too large: each range in a statement has a copy of them";
        }

    private:
        //! Options of extension ranges that were not closed yet
        struct Options {
            //! the opening bracket, or nullptr if there are none
            const char* options = nullptr;
            //! the number of ranges that they are for
            size_t count = 0;
            //! the value of \ref parts at the opening bracket
            uint64_t parts = 0;
        };

        //! the start of the current statement, or nullptr if it had a bracket already
        const char* statement;
        //! the number of commas in the current statement
        size_t commas = 0;
        //! the number of options and parts of names in the text up to now
        uint64_t parts = 0;
        //! the options in each open block; the index is the number of open braces, which check() limits
        std::array<Options, MaxTextDepth + 1> blocks;
        //! the size of all copies
        uint64_t size = 0;
        //! true if a statement has too many ranges
        bool too_many = false;

        //! Returns true if a statement starts with "extensions" and a number
        /** The number tells it from a field with this name in a value in braces.  The keywords for the visibility of
            types in edition 2024 are skipped, so that it does not matter if a parser refuses them here or not
        */
        DLLLOCAL static bool isExtensions(const char* p, const char* bracket, const char* end) {
            static constexpr char Word[] = "extensions";
            static constexpr size_t WordSize = sizeof(Word) - 1;

            p = skipSpace(p, bracket, end);
            for (const char* keyword : {"export", "local"}) {
                const size_t size = strlen(keyword);
                if (static_cast<size_t>(bracket - p) > size && !memcmp(p, keyword, size)) {
                    const char* next = skipSpace(p + size, bracket, end);
                    if (next > p + size) {
                        p = next;
                    }
                }
            }
            if (static_cast<size_t>(bracket - p) <= WordSize || memcmp(p, Word, WordSize)) {
                return false;
            }
            const char* number = skipSpace(p + WordSize, bracket, end);
            return number > p + WordSize && number < bracket && qore_isdigit(*number);
        }

        //! Returns the first character that is not in whitespace or a comment, or \a bracket
        DLLLOCAL static const char* skipSpace(const char* p, const char* bracket, const char* end) {
            for (; p < bracket; ++p) {
                if (*p == '/' && p + 1 < end && (p[1] == '/' || p[1] == '*')) {
                    p = p[1] == '/' ? skipLine(p, end) : skipBlockComment(p, end);
                } else if (!isSpace(*p)) {
                    return p;
                }
            }
            return bracket;
        }

        //! Returns true for whitespace, and for the control characters that the tokenizer skips as errors
        DLLLOCAL static bool isSpace(char c) {
            return static_cast<unsigned char>(c) <= ' ' || static_cast<unsigned char>(c) >= 0x7f;
        }
    };

    DLLLOCAL static void close(unsigned& count) {
        if (count) {
            --count;
        }
    }

    //! Returns the last character of the string that starts at \a p; it ends at its quote, a newline or a NUL character
    DLLLOCAL static const char* skipString(const char* p, const char* end) {
        const char quote = *p;
        for (++p; p < end; ++p) {
            if (*p == quote || *p == '\n' || !*p) {
                return p;
            }
            // an escaped quote or backslash does not end the string or start another escape sequence
            if (*p == '\\' && p + 1 < end && p[1] != '\n' && p[1]) {
                ++p;
            }
        }
        return end - 1;
    }

    //! Returns the last character of the comment that starts at \a p; it ends at a newline or a NUL character
    DLLLOCAL static const char* skipLine(const char* p, const char* end) {
        while (p < end && *p != '\n' && *p) {
            ++p;
        }
        return p < end ? p : end - 1;
    }

    //! Returns the last character of the comment that starts at \a p; it ends at its end mark or a NUL character
    DLLLOCAL static const char* skipBlockComment(const char* p, const char* end) {
        for (p += 2; p < end; ++p) {
            if (!*p || (*p == '*' && p + 1 < end && p[1] == '/')) {
                return *p ? p + 1 : p;
            }
        }
        return end - 1;
    }
};

//! The ranges of reserved and extension numbers of a type
class NumberRanges {
public:
    //! Adds ranges
    /** @param ranges the ranges
        @param inclusive true if the end is the last number of the range, false if it is the number after it
        @param what the kind of the ranges for error messages
    */
    template <typename T>
    DLLLOCAL void add(const T& ranges, bool inclusive, const char* what) {
        for (const auto& range : ranges) {
            list.push_back({range.start(), static_cast<int64_t>(range.end()) - (inclusive ? 0 : 1), what});
        }
    }

    //! Returns an error message if a range is empty or has a number of another one, or an empty string
    /** protobuf makes an error message for each pair of ranges that overlap
    */
    DLLLOCAL std::string check(const std::string& name) {
        std::sort(list.begin(), list.end(), [](const Range& a, const Range& b) { return a.first < b.first; });
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].last < list[i].first) {
                return "type '" + name + "' has " + list[i].what + " numbers from " + std::to_string(list[i].first)
                    + " to " + std::to_string(list[i].last) + ", which is not a valid range";
            }
            if (i && list[i].first <= list[i - 1].last) {
                return "type '" + name + "' has the number " + std::to_string(list[i].first) + " in two ranges of "
                    "reserved or extension numbers";
            }
        }
        return {};
    }

    DLLLOCAL double size() const {
        return static_cast<double>(list.size());
    }

private:
    struct Range {
        int64_t first;
        int64_t last;
        const char* what;
    };

    std::vector<Range> list;
};

//! Checks the ranges of a type; \a numbers is the number of its fields or values
static std::string check_ranges(NumberRanges& ranges, double numbers, const std::string& name,
        SchemaContents& contents) {
    std::string error = ranges.check(name);
    if (!error.empty()) {
        return error;
    }
    contents.range_checks += ranges.size() * (ranges.size() + numbers);
    return {};
}

//! Checks the ranges of reserved and extension numbers of a message type
/** @param type the type
    @param name the full name of the type
    @param contents the number of the comparisons that protobuf makes is added here

    @return an error message, or an empty string if there is no error
*/
static std::string check_ranges(const google::protobuf::DescriptorProto& type, const std::string& name,
        SchemaContents& contents) {
    contents.extensions += type.extension_size();
    if (!type.reserved_range_size() && !type.extension_range_size()) {
        return {};
    }
    if (std::max(type.reserved_range_size(), type.extension_range_size()) > MaxNumberRanges) {
        return "a type has more than " + std::to_string(MaxNumberRanges) + " ranges of reserved or extension numbers";
    }
    contents.max_extension_ranges = std::max(contents.max_extension_ranges,
        static_cast<double>(type.extension_range_size()));
    NumberRanges ranges;
    ranges.add(type.reserved_range(), false, "reserved");
    ranges.add(type.extension_range(), false, "extension");
    return check_ranges(ranges, type.field_size(), name, contents);
}

//! Checks that protobuf does not need too long for the errors of elements with the number of an earlier element
/** @param elements the fields of a type or the values of an enum
    @param ranges the number of ranges that protobuf looks at with the elements
    @param contents the work for the errors is added here
    @param number set to the lowest repeated number

    @return False if protobuf would need too long
*/
template <typename T>
static bool check_numbers(const google::protobuf::RepeatedPtrField<T>& elements, int ranges, SchemaContents& contents,
        int32_t& number) {
    // the numbers of most types and enums increase
    if (std::adjacent_find(elements.begin(), elements.end(), [](const T& a, const T& b) {
            return a.number() >= b.number();
        }) == elements.end()) {
        return true;
    }
    std::vector<int32_t> numbers;
    numbers.reserve(elements.size());
    for (const T& element : elements) {
        numbers.push_back(element.number());
    }
    std::sort(numbers.begin(), numbers.end());
    const auto first = std::adjacent_find(numbers.begin(), numbers.end());
    if (first == numbers.end()) {
        return true;
    }
    number = *first;
    const double all = static_cast<double>(numbers.size());
    numbers.erase(std::unique(first, numbers.end()), numbers.end());
    contents.repeated_numbers += (all - static_cast<double>(numbers.size())) * (all + ranges);
    return contents.repeated_numbers <= MaxRepeatedNumberWork;
}

//! Checks that protobuf does not need too long for the errors of fields with the number of an earlier field
/** @param type the type
    @param name the full name of the type
    @param contents the work for the errors is added here

    @return an error message, or an empty string if there is no error, or if protobuf can report the errors
*/
static std::string check_field_numbers(const google::protobuf::DescriptorProto& type, const std::string& name,
        SchemaContents& contents) {
    int32_t number = 0;
    if (check_numbers(type.field(), type.reserved_range_size() + type.extension_range_size(), contents, number)) {
        return {};
    }
    return "type '" + name + "' has more than one field with the number " + std::to_string(number)
        + ", and the schema repeats too many numbers to report each one";
}

//! Checks that protobuf does not need too long for the errors of enum values with the number of an earlier value
/** @param type the enum with its options: an enum with \c allow_alias can have several names for a number
    @param name the full name of the enum
    @param contents the work for the errors is added here

    @return an error message, or an empty string if there is no error, or if protobuf can report the errors
*/
static std::string check_value_numbers(const google::protobuf::EnumDescriptorProto& type, const std::string& name,
        SchemaContents& contents) {
    int32_t number = 0;
    if (type.options().allow_alias() || check_numbers(type.value(), 0, contents, number)) {
        return {};
    }
    return "enum '" + name + "' has more than one value with the number " + std::to_string(number)
        + ", and the schema repeats too many numbers to report each one";
}

//! Checks the ranges of reserved numbers of an enum
static std::string check_ranges(const google::protobuf::EnumDescriptorProto& type, const std::string& name,
        SchemaContents& contents) {
    if (!type.reserved_range_size()) {
        return {};
    }
    if (type.reserved_range_size() > MaxNumberRanges) {
        return "a type has more than " + std::to_string(MaxNumberRanges) + " ranges of reserved numbers";
    }
    NumberRanges ranges;
    ranges.add(type.reserved_range(), true, "reserved");
    return check_ranges(ranges, type.value_size(), name, contents);
}

//! Sets the options of a schema that protobuf defines, and takes out all others (qore#9716)
/** protobuf looks up the options of a file while it builds the file, before it has checked the types there, creates
    messages of these types for their values, and ends the process if something is wrong with them.  It has nothing to
    do if there are no such options.  The options that protobuf defines are known here, with their types, and are set in
    the same way; custom options, whose names are in parentheses, are not looked up
*/
class SchemaOptions {
public:
    typedef std::function<void(const google::protobuf::UninterpretedOption*, std::string&&)> error_t;

    /** @param serialized true if the options can have values that were set by another program
        @param custom the options that are taken out are added here
        @param add_error called for each error, with the option if there is one
    */
    DLLLOCAL SchemaOptions(bool serialized, CustomOptions& custom, error_t add_error) : serialized(serialized),
            custom(custom), add_error(std::move(add_error)) {
    }

    //! Sets the options of an element
    /** @param element the element
        @param path where it is, or nullptr for the file
        @param name the full name of the element or of the one around it, for errors

        @return false if there is an error in these options
    */
    template <typename T>
    DLLLOCAL bool apply(T& element, const SchemaPath* path, const std::string& name) {
        return !element.has_options() || apply(*element.mutable_options(),
            *element.mutable_options()->mutable_uninterpreted_option(), path, name);
    }

    //! Adds an error that is not one of an option in a text
    DLLLOCAL void addError(std::string&& error) {
        add_error(nullptr, std::move(error));
        failed = true;
    }

    DLLLOCAL bool hasFailed() const {
        return failed;
    }

private:
    typedef google::protobuf::RepeatedPtrField<google::protobuf::UninterpretedOption> list_t;

    //! The extensions in the value of an option are custom options as well
    class Finder : public google::protobuf::TextFormat::Finder {
    public:
        DLLLOCAL const google::protobuf::FieldDescriptor* FindExtension(google::protobuf::Message*,
                const std::string&) const override {
            return nullptr;
        }
    };

    //! Keeps the first error in the value of an option
    class ValueErrors : public google::protobuf::io::ErrorCollector {
    public:
#ifdef QORE_PROTOBUF_V22_PLUS
        DLLLOCAL void RecordError(int, google::protobuf::io::ColumnNumber, absl::string_view message) override {
#else
        DLLLOCAL void AddError(int, google::protobuf::io::ColumnNumber, const std::string& message) override {
#endif
            if (error.empty()) {
                error = std::string(message);
            }
        }

        std::string error;
    };

    //! the maximum number of brackets in the value of an option in braces; those that protobuf defines need a few
    static constexpr int MaxValueBrackets = 100;

    //! the maximum size of the name of an option in an error message
    static constexpr size_t MaxNameSize = 1000;

    bool serialized;
    CustomOptions& custom;
    error_t add_error;
    bool failed = false;
    //! the fields that were set by an option in the text of the current element: an option can be set only once
    std::vector<std::pair<const google::protobuf::Message*, const google::protobuf::FieldDescriptor*>> set_fields;

    DLLLOCAL bool apply(google::protobuf::Message& options, list_t& list, const SchemaPath* path,
            const std::string& name) {
        set_fields.clear();
        list_t other;
        for (google::protobuf::UninterpretedOption& option : list) {
            bool is_custom = false;
            std::string error = set(options, option, is_custom);
            if (!error.empty()) {
                if (serialized && !name.empty()) {
                    // there are no positions
                    std::string where = name;
                    limit_text(where, MaxNameSize);
                    error += " (in '" + where + "')";
                }
                add_error(&option, std::move(error));
                failed = true;
                return false;
            }
            if (is_custom) {
                other.Add()->Swap(&option);
            }
        }
        list.Clear();
        std::unique_ptr<google::protobuf::Message> rest;
        if (serialized) {
            takeUnknown(options, rest);
        }
        if (!other.empty()) {
            if (!rest) {
                rest.reset(options.New());
            }
            const google::protobuf::Reflection* refl = rest->GetReflection();
            const google::protobuf::FieldDescriptor* field = getListField(*rest);
            for (google::protobuf::UninterpretedOption& option : other) {
                static_cast<google::protobuf::UninterpretedOption*>(refl->AddMessage(rest.get(), field))->Swap(&option);
            }
        }
        if (rest) {
            custom.add(path, rest->SerializePartialAsString());
        }
        return true;
    }

    DLLLOCAL static const google::protobuf::FieldDescriptor* getListField(const google::protobuf::Message& options) {
        const google::protobuf::FieldDescriptor* rv
            = options.GetDescriptor()->FindFieldByName("uninterpreted_option");
        assert(rv);
        return rv;
    }

    //! Moves the unknown fields and the extensions of a message to another one, also those of the messages in it
    /** @param msg the options or a message in them; the recursion ends as protobuf's own definitions do
        @param rest a message of the same type, which is created if it is needed
    */
    DLLLOCAL static void takeUnknown(google::protobuf::Message& msg,
            std::unique_ptr<google::protobuf::Message>& rest) {
        const google::protobuf::Reflection* refl = msg.GetReflection();
        auto get_rest = [&]() {
            if (!rest) {
                rest.reset(msg.New());
            }
            return rest.get();
        };
        if (!refl->GetUnknownFields(msg).empty()) {
            refl->MutableUnknownFields(&msg)->Swap(refl->MutableUnknownFields(get_rest()));
        }
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        refl->ListFields(msg, &fields);
        std::vector<const google::protobuf::FieldDescriptor*> extensions;
        for (const google::protobuf::FieldDescriptor* field : fields) {
            if (field->is_extension()) {
                extensions.push_back(field);
            } else if (field->message_type() && !field->is_repeated()) {
                std::unique_ptr<google::protobuf::Message> child;
                takeUnknown(*refl->MutableMessage(&msg, field), child);
                if (child) {
                    refl->SetAllocatedMessage(get_rest(), child.release(), field);
                }
            }
        }
        if (!extensions.empty()) {
            refl->SwapFields(&msg, get_rest(), extensions);
        }
    }

    //! Records that a field is set by an option; returns false if it was set by another one before
    DLLLOCAL bool addSetField(const google::protobuf::Message& msg, const google::protobuf::FieldDescriptor* field) {
        if (field->is_repeated()) {
            return true;
        }
        // there are not more elements than fields in protobuf's definition of the options
        if (std::find(set_fields.begin(), set_fields.end(), std::make_pair(&msg, field)) != set_fields.end()) {
            return false;
        }
        set_fields.emplace_back(&msg, field);
        return true;
    }

    //! Sets an option in the message with the options of the element
    /** @param options the options of the element
        @param option the option
        @param is_custom set to true if the option is a custom one, or has values of such ones

        @return an error message, or an empty string if there is no error
    */
    DLLLOCAL std::string set(google::protobuf::Message& options, const google::protobuf::UninterpretedOption& option,
            bool& is_custom) {
        std::string name;
        auto get_error = [&name](const char* text) {
            limit_text(name, MaxNameSize);
            return "option '" + name + "' " + text;
        };
        // the parser accepts parentheses with nothing in them, and the descriptors could not be serialized then
        for (const auto& part : option.name()) {
            if (part.name_part().empty()) {
                for (const auto& i : option.name()) {
                    name += name.empty() ? "" : ".";
                    name += i.is_extension() ? "(" + i.name_part() + ")" : i.name_part();
                    if (name.size() > MaxNameSize) {
                        break;
                    }
                }
                return get_error("has a name with an empty part");
            }
        }
        // find the field first: the option can still turn out to be a custom one
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        const google::protobuf::Descriptor* type = options.GetDescriptor();
        for (const auto& part : option.name()) {
            if (part.is_extension()) {
                is_custom = true;
                return {};
            }
            if (!fields.empty()) {
                if (!type) {
                    return get_error("has no fields");
                }
                if (fields.back()->is_repeated()) {
                    return get_error("can have more than one value, whose fields cannot be set separately");
                }
                name += '.';
            }
            name += part.name_part();
            const google::protobuf::FieldDescriptor* field = type->FindFieldByName(part.name_part());
            if (!field || field->message_type() == google::protobuf::UninterpretedOption::descriptor()) {
                return get_error("is not defined by protobuf; the name of a custom option is in parentheses");
            }
            fields.push_back(field);
            type = field->message_type();
        }
        if (fields.empty()) {
            return "an option has no name";
        }
        google::protobuf::Message* msg = &options;
        const google::protobuf::FieldDescriptor* field = fields.back();
        for (size_t i = 0; i + 1 < fields.size(); ++i) {
            // a message whose fields were set separately cannot be set as a whole later
            addSetField(*msg, fields[i]);
            msg = msg->GetReflection()->MutableMessage(msg, fields[i]);
        }
        if (!addSetField(*msg, field)) {
            return get_error("was already set");
        }
        const google::protobuf::Reflection* refl = msg->GetReflection();
        switch (field->cpp_type()) {
            case google::protobuf::FieldDescriptor::CPPTYPE_BOOL: {
                const bool value = option.identifier_value() == "true";
                if (!value && option.identifier_value() != "false") {
                    return get_error("must be true or false");
                }
                if (value && field->number() == google::protobuf::MessageOptions::kMapEntryFieldNumber
                        && msg->GetDescriptor() == google::protobuf::MessageOptions::descriptor()) {
                    return MapEntryError;
                }
                if (field->is_repeated()) {
                    refl->AddBool(msg, field, value);
                } else {
                    refl->SetBool(msg, field, value);
                }
                return {};
            }
            case google::protobuf::FieldDescriptor::CPPTYPE_ENUM: {
                const google::protobuf::EnumValueDescriptor* value = option.has_identifier_value()
                    ? field->enum_type()->FindValueByName(option.identifier_value()) : nullptr;
                if (!value) {
                    return get_error("does not have the name of one of its values");
                }
                if (field->is_repeated()) {
                    refl->AddEnum(msg, field, value);
                } else {
                    refl->SetEnum(msg, field, value);
                }
                return {};
            }
            case google::protobuf::FieldDescriptor::CPPTYPE_STRING:
                if (!option.has_string_value()) {
                    return get_error("must be a string in quotes");
                }
                if (field->is_repeated()) {
                    refl->AddString(msg, field, option.string_value());
                } else {
                    refl->SetString(msg, field, option.string_value());
                }
                return {};
            case google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE: {
                std::string error = setMessage(*msg, field, option, is_custom);
                return error.empty() ? error : get_error(error.c_str());
            }
            default:
                // no option that protobuf defines has a number as its value
                return get_error("has a type that is not supported");
        }
    }

    //! Sets an option with a value in braces; returns an error message or an empty string
    DLLLOCAL std::string setMessage(google::protobuf::Message& msg, const google::protobuf::FieldDescriptor* field,
            const google::protobuf::UninterpretedOption& option, bool& is_custom) {
        if (!option.has_aggregate_value()) {
            return "must have a value in braces, or its fields must be set separately";
        }
        const std::string& text = option.aggregate_value();
        // protobuf calls itself for each level
        if (std::count_if(text.begin(), text.end(), [](char c) { return c == '{' || c == '<' || c == '['; })
                > MaxValueBrackets) {
            return "has more than " + std::to_string(MaxValueBrackets) + " brackets in its value";
        }
        const google::protobuf::Reflection* refl = msg.GetReflection();
        // a message of a type that is compiled into the library
        std::unique_ptr<google::protobuf::Message> value(refl->GetMessageFactory()->GetPrototype(
            field->message_type())->New());
        Finder finder;
        ValueErrors errors;
        google::protobuf::TextFormat::Parser parser;
        parser.SetFinder(&finder);
        parser.RecordErrorsTo(&errors);
        parser.AllowUnknownExtension(true);
        if (!parser.ParseFromString(text, value.get())) {
            limit_text(errors.error, MaxNameSize);
            return "has an invalid value: " + errors.error;
        }
        // the custom options in the value were skipped
        if (field->message_type()->extension_range_count() && text.find('[') != std::string::npos) {
            is_custom = true;
        }
        if (field->is_repeated()) {
            refl->AddMessage(&msg, field)->CopyFrom(*value);
            return {};
        }
        google::protobuf::Message* target = refl->MutableMessage(&msg, field);
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        value->GetReflection()->ListFields(*value, &fields);
        for (const google::protobuf::FieldDescriptor* f : fields) {
            addSetField(*target, f);
        }
        target->MergeFrom(*value);
        return {};
    }
};

//! Checks a file before protobuf builds it, and sets its options
class SchemaChecker {
public:
    /** @param contents what the file has is added here
        @param options sets the options; errors are added there
    */
    DLLLOCAL SchemaChecker(SchemaContents& contents, SchemaOptions& options) : contents(contents), options(options) {
    }

    //! Returns false if there is an error, which was added to the options
    DLLLOCAL bool check(google::protobuf::FileDescriptorProto& file) {
        std::string error;
        if (!checkFile(file, error)) {
            options.addError(std::move(error));
        }
        return !options.hasFailed();
    }

private:
    typedef google::protobuf::FileDescriptorProto File;
    typedef google::protobuf::DescriptorProto Type;
    typedef google::protobuf::FieldDescriptorProto Field;
    typedef google::protobuf::EnumDescriptorProto Enum;
    typedef google::protobuf::ServiceDescriptorProto Service;

    SchemaContents& contents;
    SchemaOptions& options;
    //! the full name of the current element
    std::string scope;
    //! the number of periods in it
    size_t dots = 0;

    //! Adds the name of an element to the full name while the element is checked
    class Element {
    public:
        DLLLOCAL Element(SchemaChecker& checker, const std::string& name) : checker(checker),
                size(checker.scope.size()), dots(checker.dots) {
            if (size) {
                checker.scope += '.';
                ++checker.dots;
            }
            checker.scope += name;
            checker.dots += count_dots(name);
            checker.contents.full_name_size += checker.scope.size() + 1;
        }

        DLLLOCAL ~Element() {
            checker.scope.resize(size);
            checker.dots = dots;
        }

        Element(const Element&) = delete;
        Element& operator=(const Element&) = delete;

    private:
        SchemaChecker& checker;
        size_t size;
        size_t dots;
    };

    //! Returns false if the limits of the names are exceeded
    DLLLOCAL bool checkNames(std::string& error) const {
        if (contents.full_name_size > MaxFullNameSize) {
            error = "the full names of all elements have more than " + std::to_string(MaxFullNameSize) + " bytes";
            return false;
        }
        if (contents.lookup_size > MaxLookupSize) {
            error = LookupError;
            return false;
        }
        return true;
    }

    //! Counts a name that protobuf looks up in the scope of the current element
    DLLLOCAL void addName(const std::string& name) {
        if (!name.empty()) {
            contents.lookup_size += get_lookup_size(name, scope.size(), dots);
            contents.imports.addName(name, count_scopes(dots));
        }
    }

    DLLLOCAL bool checkFile(File& file, std::string& error) {
        contents.imports.addFile(file);
        contents.extensions += file.extension_size();
        // with an edition, protobuf makes a group of a field with a feature
        if (file.syntax() == "editions") {
            contents.groups = true;
        }
        scope = file.package();
        dots = count_dots(scope);
        if (!check_map_entries(file.message_type(), file.extension(), nullptr, scope, contents)) {
            error = MapEntryError;
            return false;
        }
        options.apply(file, nullptr, scope);
        for (int i = 0, e = file.message_type_size(); i < e; ++i) {
            const SchemaPath path{nullptr, File::kMessageTypeFieldNumber, i};
            if (!checkType(*file.mutable_message_type(i), path, error)) {
                return false;
            }
        }
        for (int i = 0, e = file.enum_type_size(); i < e; ++i) {
            const SchemaPath path{nullptr, File::kEnumTypeFieldNumber, i};
            if (!checkEnum(*file.mutable_enum_type(i), path, error)) {
                return false;
            }
        }
        for (int i = 0, e = file.service_size(); i < e; ++i) {
            const SchemaPath path{nullptr, File::kServiceFieldNumber, i};
            if (!checkService(*file.mutable_service(i), path, error)) {
                return false;
            }
        }
        for (int i = 0, e = file.extension_size(); i < e; ++i) {
            const SchemaPath path{nullptr, File::kExtensionFieldNumber, i};
            if (!checkField(*file.mutable_extension(i), path, error)) {
                return false;
            }
        }
        if (!contents.imports.check()) {
            error = ImportError;
            return false;
        }
        if (contents.range_checks + contents.extensions * contents.max_extension_ranges > MaxRangeChecks) {
            error = RangeError;
            return false;
        }
        return true;
    }

    //! the recursion is limited by the nesting limit of the parser that made the message (100 levels)
    DLLLOCAL bool checkType(Type& type, const SchemaPath& path, std::string& error) {
        const Element element(*this, type.name());
        if (!checkNames(error)) {
            return false;
        }
        error = check_ranges(type, scope, contents);
        if (error.empty()) {
            error = check_field_numbers(type, scope, contents);
        }
        if (!error.empty()) {
            return false;
        }
        if (!check_map_entries(type.nested_type(), type.extension(), &type, scope, contents)) {
            error = MapEntryError;
            return false;
        }
        options.apply(type, &path, scope);
        for (int i = 0, e = type.field_size(); i < e; ++i) {
            const SchemaPath field_path{&path, Type::kFieldFieldNumber, i};
            if (!checkField(*type.mutable_field(i), field_path, error)) {
                return false;
            }
        }
        for (int i = 0, e = type.nested_type_size(); i < e; ++i) {
            const SchemaPath type_path{&path, Type::kNestedTypeFieldNumber, i};
            if (!checkType(*type.mutable_nested_type(i), type_path, error)) {
                return false;
            }
        }
        for (int i = 0, e = type.enum_type_size(); i < e; ++i) {
            const SchemaPath enum_path{&path, Type::kEnumTypeFieldNumber, i};
            if (!checkEnum(*type.mutable_enum_type(i), enum_path, error)) {
                return false;
            }
        }
        for (int i = 0, e = type.extension_size(); i < e; ++i) {
            const SchemaPath field_path{&path, Type::kExtensionFieldNumber, i};
            if (!checkField(*type.mutable_extension(i), field_path, error)) {
                return false;
            }
        }
        for (int i = 0, e = type.extension_range_size(); i < e; ++i) {
            const SchemaPath range_path{&path, Type::kExtensionRangeFieldNumber, i};
            if (!options.apply(*type.mutable_extension_range(i), &range_path, scope)) {
                // the parser gives each range of a list the options of the list, but only the first one has positions;
                // so a message has at most one error for the options of its ranges
                break;
            }
        }
        for (int i = 0, e = type.oneof_decl_size(); i < e; ++i) {
            const SchemaPath oneof_path{&path, Type::kOneofDeclFieldNumber, i};
            const Element oneof(*this, type.oneof_decl(i).name());
            if (!checkNames(error)) {
                return false;
            }
            options.apply(*type.mutable_oneof_decl(i), &oneof_path, scope);
        }
        return true;
    }

    DLLLOCAL bool checkField(Field& field, const SchemaPath& path, std::string& error) {
        const Element element(*this, field.name());
        addName(field.type_name());
        addName(field.extendee());
        // protobuf looks up the default value from the full name of the enum type; the parser does not set the type
        if (field.has_default_value() && !field.default_value().empty() && !field.type_name().empty()
                && (!field.has_type() || field.type() == Field::TYPE_ENUM)) {
            const std::string& type_name = field.type_name();
            const bool full = type_name[0] == '.';
            const size_t type_dots = count_dots(type_name) + (full ? 0 : dots + 1);
            contents.lookup_size += get_lookup_size(field.default_value(),
                type_name.size() + (full ? 0 : scope.size() + 1), type_dots);
            contents.imports.addName(field.default_value(), count_scopes(type_dots));
        }
        if (!checkNames(error)) {
            return false;
        }
        if (field.has_type() && field.type() == Field::TYPE_GROUP) {
            contents.groups = true;
        }
        options.apply(field, &path, scope);
        if (field.has_options() && is_weak(field.options())) {
            error = "message field '" + scope + "' has the option 'weak', which protobuf does not support in messages "
                "of types that are created at runtime";
            return false;
        }
        return true;
    }

    DLLLOCAL bool checkEnum(Enum& type, const SchemaPath& path, std::string& error) {
        const Element element(*this, type.name());
        error = check_ranges(type, scope, contents);
        if (!error.empty()) {
            return false;
        }
        // sets allow_alias for the next check; after an error in the options, the schema is refused at the end of the
        // check in any case, and allow_alias may not be set
        if (options.apply(type, &path, scope)) {
            error = check_value_numbers(type, scope, contents);
            if (!error.empty()) {
                return false;
            }
        }
        for (int i = 0, e = type.value_size(); i < e; ++i) {
            const Element value(*this, type.value(i).name());
            if (!checkNames(error)) {
                return false;
            }
            const SchemaPath value_path{&path, Enum::kValueFieldNumber, i};
            options.apply(*type.mutable_value(i), &value_path, scope);
        }
        return checkNames(error);
    }

    DLLLOCAL bool checkService(Service& service, const SchemaPath& path, std::string& error) {
        const Element element(*this, service.name());
        options.apply(service, &path, scope);
        for (int i = 0, e = service.method_size(); i < e; ++i) {
            const Element method(*this, service.method(i).name());
            addName(service.method(i).input_type());
            addName(service.method(i).output_type());
            if (!checkNames(error)) {
                return false;
            }
            const SchemaPath method_path{&path, Service::kMethodFieldNumber, i};
            options.apply(*service.mutable_method(i), &method_path, scope);
        }
        return checkNames(error);
    }

    //! Returns true for the option \c weak
    DLLLOCAL static bool is_weak(const google::protobuf::FieldOptions& options) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        return options.weak();
#pragma GCC diagnostic pop
    }
};

//! Gives the parser a text that ends after the first syntax error (qore#9716)
/** After an error, the parser looks for the end of the block, and calls itself for each block in it; it does not count
    the levels there, and can take two closing braces for one, so the check of the nesting does not limit them.  The
    errors that it reports because the text ends are not recorded
*/
class QoreProtobufSchema::CheckedInputStream : public google::protobuf::io::ZeroCopyInputStream {
public:
    DLLLOCAL CheckedInputStream(const std::string& text, ErrorCollector& errors)
            : in(text.data(), static_cast<int>(text.size()), BlockSize), errors(errors), count(errors.size()) {
    }

    DLLLOCAL ~CheckedInputStream() override {
        errors.ignore(false);
    }

    DLLLOCAL bool Next(const void** data, int* size) override {
        if (errors.size() != count) {
            errors.ignore(true);
            return false;
        }
        return in.Next(data, size);
    }

    DLLLOCAL void BackUp(int size) override {
        in.BackUp(size);
    }

    DLLLOCAL bool Skip(int size) override {
        return in.Skip(size);
    }

    DLLLOCAL int64_t ByteCount() const override {
        return in.ByteCount();
    }

private:
    //! the parser gets at most this many bytes after an error
    static constexpr int BlockSize = 256;

    google::protobuf::io::ArrayInputStream in;
    ErrorCollector& errors;
    size_t count;
};

// CheckedSourceTree implementation
#ifdef QORE_PROTOBUF_V22_PLUS
google::protobuf::io::ZeroCopyInputStream* QoreProtobufSchema::CheckedSourceTree::Open(absl::string_view filename) {
#else
google::protobuf::io::ZeroCopyInputStream* QoreProtobufSchema::CheckedSourceTree::Open(const std::string& filename) {
#endif
    // protobuf asks for a file also when a file name that the schema does not have is looked up later
    if (!xsink) {
        last_error = "file not found: " + std::string(filename);
        return nullptr;
    }
    // protobuf calls itself for each file in a chain of imports, and reads each file here
    if (*xsink || check_parser_stack(++files, xsink) || qore_check_cancel(xsink, "loading .proto file")) {
        last_error = "loading was stopped";
        return nullptr;
    }
    // a file is read once, also if it is parsed again
    auto i = texts.find(std::string(filename));
    if (i != texts.end()) {
        return new CheckedInputStream(i->second, errors);
    }
    std::unique_ptr<google::protobuf::io::ZeroCopyInputStream> in(source->Open(filename));
    if (!in) {
        last_error = source->GetLastErrorMessage();
        return nullptr;
    }
    // the text that was checked is the text that is parsed, also if the file changes
    std::string text;
    const void* data;
    int size;
    while (in->Next(&data, &size)) {
        if (text.size() + size > static_cast<size_t>(std::numeric_limits<int>::max())) {
            last_error = "the file is too large";
            return nullptr;
        }
        text.append(static_cast<const char*>(data), size);
    }
    std::string error = SchemaTextNesting::check(text.data(), text.size());
    if (!error.empty()) {
        last_error = std::move(error);
        return nullptr;
    }
    const std::string& kept = texts.emplace(std::string(filename), std::move(text)).first->second;
    return new CheckedInputStream(kept, errors);
}

std::string QoreProtobufSchema::CheckedSourceTree::GetLastErrorMessage() {
    return last_error;
}

// SchemaDatabase implementation
QoreProtobufSchema::SchemaDatabase::SchemaDatabase(CheckedSourceTree& source, ErrorCollector& errors,
        SchemaContents& contents, std::map<std::string, CustomOptions>& custom) : source(source), errors(errors),
        database(&source), contents(&contents), custom(custom) {
    database.RecordErrorsTo(&errors);
}

bool QoreProtobufSchema::SchemaDatabase::FindFileByName(name_arg_t filename_arg,
        google::protobuf::FileDescriptorProto* output) {
    // protobuf asks for a file also when a name that the schema does not have is looked up later
    if (!contents) {
        return false;
    }
    const std::string filename(filename_arg);
    const size_t count = errors.size();
    source.clearLastError();
    if (!database.FindFileByName(filename_arg, output)) {
        // from protobuf 37, the reason why a file that another one imports cannot be read is not reported
        if (errors.size() == count) {
            std::string error = source.GetLastErrorMessage();
            if (!error.empty()) {
                errors.add(filename + ":0:1: " + error);
            }
        }
        return false;
    }
    // protobuf's parser has recorded where each option is
    google::protobuf::DescriptorPool::ErrorCollector* text_errors = database.GetValidationErrorCollector();
    CustomOptions options;
    SchemaOptions schema_options(false, options, [&](const google::protobuf::UninterpretedOption* option,
            std::string&& error) {
        if (!option) {
            errors.add(filename + ": " + error);
            return;
        }
#ifdef QORE_PROTOBUF_V22_PLUS
        text_errors->RecordError(filename, {}, option, google::protobuf::DescriptorPool::ErrorCollector::OPTION_NAME,
            error);
#else
        text_errors->AddError(filename, {}, option, google::protobuf::DescriptorPool::ErrorCollector::OPTION_NAME,
            error);
#endif
    });
    if (!SchemaChecker(*contents, schema_options).check(*output)) {
        return false;
    }
    if (!options.empty()) {
        custom[filename] = std::move(options);
    }
    // the locations of the elements in the text are not used, and protobuf would copy them
    output->clear_source_code_info();
    return true;
}

bool QoreProtobufSchema::SchemaDatabase::FindFileContainingSymbol(name_arg_t,
        google::protobuf::FileDescriptorProto*) {
    return false;
}

bool QoreProtobufSchema::SchemaDatabase::FindFileContainingExtension(name_arg_t, int,
        google::protobuf::FileDescriptorProto*) {
    return false;
}

// ErrorCollector implementation
#ifdef QORE_PROTOBUF_V22_PLUS
void QoreProtobufSchema::ErrorCollector::RecordError(absl::string_view filename, int line,
        int column, absl::string_view message) {
    if (!addUnrecorded()) {
        add(std::string(filename) + ":" + std::to_string(line + 1) + ":" +
            std::to_string(column + 1) + ": " + std::string(message));
    }
}

void QoreProtobufSchema::ErrorCollector::RecordWarning(absl::string_view filename, int line,
        int column, absl::string_view message) {
    // Ignore warnings
}
#else
void QoreProtobufSchema::ErrorCollector::AddError(const std::string& filename, int line,
        int column, const std::string& message) {
    if (!addUnrecorded()) {
        add(filename + ":" + std::to_string(line + 1) + ":" +
            std::to_string(column + 1) + ": " + message);
    }
}

void QoreProtobufSchema::ErrorCollector::AddWarning(const std::string& filename, int line,
        int column, const std::string& message) {
    // Ignore warnings
}
#endif

bool QoreProtobufSchema::ErrorCollector::addUnrecorded() {
    if (ignored) {
        return true;
    }
    if (!check_error_limit(errors)) {
        return false;
    }
    ++count;
    return true;
}

void QoreProtobufSchema::ErrorCollector::add(std::string&& error) {
    if (!ignored) {
        ++count;
        add_schema_error(errors, std::move(error));
    }
}

std::string QoreProtobufSchema::ErrorCollector::getErrors() const {
    std::string result;
    for (const auto& err : errors) {
        if (!result.empty()) {
            result += "\n";
        }
        result += err;
    }
    return result;
}

// StringSourceTree implementation
void QoreProtobufSchema::StringSourceTree::addFile(const std::string& filename,
        const std::string& content) {
    files[filename] = content;
}

#ifdef QORE_PROTOBUF_V22_PLUS
google::protobuf::io::ZeroCopyInputStream* QoreProtobufSchema::StringSourceTree::Open(
        absl::string_view filename) {
    std::string fname(filename);
    auto it = files.find(fname);
    if (it == files.end()) {
        last_error = "file not found: " + fname;
        return nullptr;
    }
    return new google::protobuf::io::ArrayInputStream(it->second.data(), it->second.size());
}
#else
google::protobuf::io::ZeroCopyInputStream* QoreProtobufSchema::StringSourceTree::Open(
        const std::string& filename) {
    auto it = files.find(filename);
    if (it == files.end()) {
        last_error = "file not found: " + filename;
        return nullptr;
    }
    return new google::protobuf::io::ArrayInputStream(it->second.data(), it->second.size());
}
#endif

std::string QoreProtobufSchema::StringSourceTree::GetLastErrorMessage() {
    return last_error;
}

// DescriptorErrorCollector implementation
#ifdef QORE_PROTOBUF_V22_PLUS
void QoreProtobufSchema::DescriptorErrorCollector::RecordError(absl::string_view filename,
        absl::string_view element_name,
        const google::protobuf::Message* descriptor, ErrorLocation location,
        absl::string_view message) {
    if (!check_error_limit(errors)) {
        add_schema_error(errors, std::string(filename) + ": " + std::string(element_name) + ": "
            + std::string(message));
    }
}
#else
void QoreProtobufSchema::DescriptorErrorCollector::AddError(const std::string& filename,
        const std::string& element_name,
        const google::protobuf::Message* descriptor, ErrorLocation location,
        const std::string& message) {
    if (!check_error_limit(errors)) {
        add_schema_error(errors, filename + ": " + element_name + ": " + message);
    }
}
#endif

std::string QoreProtobufSchema::DescriptorErrorCollector::getErrors() const {
    std::string result;
    for (const auto& err : errors) {
        if (!result.empty()) {
            result += "\n";
        }
        result += err;
    }
    return result;
}

// QoreProtobufSchema constructors
QoreProtobufSchema::QoreProtobufSchema(const char* path, const char* proto_file,
        ExceptionSink* xsink) {
    // the code of another protobuf library version must not run on this module's objects (qore#8402)
    if (protobuf_check_library_conflict(xsink)) {
        return;
    }
    // Check for thread cancellation / program interrupt before I/O
    if (qore_check_cancel(xsink, "loading .proto file")) {
        return;
    }

    // Check sandbox filesystem restrictions before accessing disk; a policy check honors an active policy barrier
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh) {
        if (!smh->checkFilesystemAccess(path, QSEC_READ, xsink)) {
            return;
        }
    }

    error_collector = std::make_unique<ErrorCollector>();
    disk_source_tree = std::make_unique<google::protobuf::compiler::DiskSourceTree>();
    disk_source_tree->MapPath("", path);

    if (importFile(*disk_source_tree, proto_file, xsink)) {
        return;
    }
    if (!file_desc) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "failed to load proto file '%s': %s",
            proto_file, error_collector->getErrors().c_str());
        return;
    }

    factory = std::make_unique<google::protobuf::DynamicMessageFactory>(standalone_pool.get());
}

QoreProtobufSchema::QoreProtobufSchema(const QoreString& proto_content, const char* filename,
        ExceptionSink* xsink) {
    // the code of another protobuf library version must not run on this module's objects (qore#8402)
    if (protobuf_check_library_conflict(xsink)) {
        return;
    }
    error_collector = std::make_unique<ErrorCollector>();
    string_source_tree = std::make_unique<StringSourceTree>();

    const char* fname = filename && filename[0] ? filename : "input.proto";
    string_source_tree->addFile(fname, std::string(proto_content.c_str(), proto_content.size()));

    if (importFile(*string_source_tree, fname, xsink)) {
        return;
    }
    if (!file_desc) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "failed to parse proto content: %s",
            error_collector->getErrors().c_str());
        return;
    }

    factory = std::make_unique<google::protobuf::DynamicMessageFactory>(standalone_pool.get());
}

int QoreProtobufSchema::importFile(google::protobuf::compiler::SourceTree& source, const char* filename,
        ExceptionSink* xsink) {
    checked_source_tree = std::make_unique<CheckedSourceTree>(source, *error_collector);
    checked_source_tree->setLoading(xsink);

    SchemaContents contents;
    schema_database = std::make_unique<SchemaDatabase>(*checked_source_tree, *error_collector, contents,
        custom_options);
    standalone_pool = std::make_unique<google::protobuf::DescriptorPool>(schema_database.get(),
        schema_database->getErrorCollector());
    standalone_pool->EnforceWeakDependencies(true);
    file_desc = standalone_pool->FindFileByName(filename);
    schema_database->endLoading();
    if (!*xsink && file_desc) {
        checkSchema({file_desc}, contents, xsink);
    }
    checked_source_tree->endLoading();
    return *xsink ? -1 : 0;
}

static bool find_first_missing_required(const google::protobuf::Message& msg, std::string& path);

QoreProtobufSchema::QoreProtobufSchema(const QoreListNode* serialized_fds, ExceptionSink* xsink) {
    // the code of another protobuf library version must not run on this module's objects (qore#8402)
    if (protobuf_check_library_conflict(xsink)) {
        return;
    }
    if (!serialized_fds || !serialized_fds->size()) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
            "serialized descriptor list is empty");
        return;
    }

    if (check_parser_stack(serialized_fds->size(), xsink)) {
        return;
    }

    desc_error_collector = std::make_unique<DescriptorErrorCollector>();
    standalone_pool = std::make_unique<google::protobuf::DescriptorPool>(
        google::protobuf::DescriptorPool::generated_pool());

    // Deserialize all FileDescriptorProto messages first
    std::vector<google::protobuf::FileDescriptorProto> protos;
    std::vector<CustomOptions> options;
    SchemaContents contents;
    size_t total = 0;

    for (size_t i = 0; i < serialized_fds->size(); ++i) {
        if (qore_check_cancel(xsink, "deserializing protobuf descriptors")) {
            return;
        }
        QoreValue val = serialized_fds->retrieveEntry(i);
        // note: QoreValue::get() does not check the type of the value (qore#9697)
        const BinaryNode* bin = val.getType() == NT_BINARY ? val.get<BinaryNode>() : nullptr;
        if (!bin) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                "element %d in descriptor list is not binary (got %s)",
                (int)i, val.getFullTypeName());
            return;
        }

        // the size of a list element is counted also, as an empty binary value needs memory for its descriptor too
        total += bin->size() + sizeof(google::protobuf::FileDescriptorProto);
        if (total > MaxDescriptorSize) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "the serialized descriptors have more than %zu bytes",
                MaxDescriptorSize);
            return;
        }

        google::protobuf::FileDescriptorProto fdp;
        if (!fdp.ParsePartialFromArray(bin->getPtr(), bin->size())) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                "failed to deserialize FileDescriptorProto at index %d", (int)i);
            return;
        }
        // ParseFromArray() would write the path of each missing field to stderr
        if (!fdp.IsInitialized()) {
            std::string missing;
            if (find_first_missing_required(fdp, missing)) {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "failed to deserialize FileDescriptorProto at index %d: a required field is not set ('%s')",
                    (int)i, missing.c_str());
            } else {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "failed to deserialize FileDescriptorProto at index %d: a required field is not set", (int)i);
            }
            return;
        }
        if (has_too_many_parts(fdp.package().data(), fdp.package().size())) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                "the package name in the FileDescriptorProto at index %d has more than %u parts", (int)i, MaxNameParts);
            return;
        }
        std::string error;
        options.emplace_back();
        SchemaOptions schema_options(true, options.back(), [&error](const google::protobuf::UninterpretedOption*,
                std::string&& text) {
            if (error.empty()) {
                error = std::move(text);
            }
        });
        if (!SchemaChecker(contents, schema_options).check(fdp)) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "the FileDescriptorProto at index %d is invalid: %s", (int)i,
                error.c_str());
            return;
        }
        fdp.clear_source_code_info();
        protos.push_back(std::move(fdp));
    }
    for (const std::string& name : contents.group_names) {
        if (contents.entry_names.count(name)) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "a group has the type '%s' of a map field", name.c_str());
            return;
        }
    }

    // Resolve duplicate file names by appending a numeric suffix.
    // This happens when combining serialized descriptors from multiple ProtobufSchema
    // instances that were created from strings (all default to "input.proto").
    {
        std::set<std::string> names;
        for (const google::protobuf::FileDescriptorProto& p : protos) {
            names.insert(p.name());
        }
        std::map<std::string, int> name_counts;
        for (auto& p : protos) {
            int& count = name_counts[p.name()];
            if (++count > 1) {
                // Rename duplicate: "input.proto" -> "input_2.proto"
                std::string orig = p.name();
                std::string base = orig;
                std::string ext;
                size_t dot = orig.rfind('.');
                if (dot != std::string::npos) {
                    base = orig.substr(0, dot);
                    ext = orig.substr(dot);
                }
                std::string name = base + "_" + std::to_string(count) + ext;
                // another file can have the name already
                while (!names.insert(name).second) {
                    name = base + "_" + std::to_string(++count) + ext;
                }
                p.set_name(name);
            }
        }
    }

    for (size_t i = 0; i < protos.size(); ++i) {
        if (!options[i].empty()) {
            custom_options[protos[i].name()] = std::move(options[i]);
        }
    }
    if (buildFiles(protos, xsink) || checkSchema(file_descs, contents, xsink)) {
        return;
    }

    // Use the last file descriptor as the primary one
    if (!file_descs.empty()) {
        file_desc = file_descs.back();
    }

    factory = std::make_unique<google::protobuf::DynamicMessageFactory>(standalone_pool.get());
}

QoreProtobufSchema::~QoreProtobufSchema() {
}

int QoreProtobufSchema::buildFiles(const std::vector<google::protobuf::FileDescriptorProto>& protos,
        ExceptionSink* xsink) {
    // The files can be in any order.  They are built as if the list were read again and again, where each pass builds
    // the files whose dependencies have been built; the order matters, as the last file is the primary one.  The number
    // of the pass of each file is calculated, as each file could need a pass of its own.
    std::unordered_map<std::string, size_t> names;
    for (size_t i = 0; i < protos.size(); ++i) {
        [[maybe_unused]] const bool added = names.emplace(protos[i].name(), i).second;
        assert(added);
    }
    struct File {
        size_t pass = 0;
        // the number of dependencies that have no pass yet
        size_t waiting = 0;
        // the files that depend on this one
        std::vector<size_t> users;
        bool built = false;
    };
    std::vector<File> files(protos.size());
    std::vector<size_t> order;
    for (size_t i = 0; i < protos.size(); ++i) {
        for (const std::string& dep : protos[i].dependency()) {
            auto n = names.find(dep);
            if (n != names.end()) {
                files[n->second].users.push_back(i);
                ++files[i].waiting;
            } else if (!google::protobuf::DescriptorPool::generated_pool()->FindFileByName(dep)) {
                // Dependencies in the generated pool (e.g., google/protobuf/*.proto) are ready if the list has no file
                // of its own with the name: all files must use the same definitions
                ++files[i].waiting;
            }
        }
        if (!files[i].waiting) {
            order.push_back(i);
        }
    }
    // the vector grows while it is read
    for (size_t i = 0; i < order.size(); ++i) {
        const size_t file = order[i];
        for (size_t user : files[file].users) {
            files[user].pass = std::max(files[user].pass, files[file].pass + (file > user ? 1 : 0));
            if (!--files[user].waiting) {
                order.push_back(user);
            }
        }
    }
    std::sort(order.begin(), order.end(), [&files] (size_t l, size_t r) {
        return files[l].pass != files[r].pass ? files[l].pass < files[r].pass : l < r;
    });

    for (size_t i = 0; i < order.size(); ++i) {
        if (!((i + 1) % 256) && qore_check_cancel(xsink, "building a protobuf schema")) {
            return -1;
        }
        const google::protobuf::FileDescriptorProto& proto = protos[order[i]];
        const google::protobuf::FileDescriptor* fd = standalone_pool->BuildFileCollectingErrors(proto,
            desc_error_collector.get());
        if (!fd) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "failed to build descriptor for '%s': %s",
                proto.name().c_str(), desc_error_collector->getErrors().c_str());
            return -1;
        }
        file_descs.push_back(fd);
        files[order[i]].built = true;
    }

    if (order.size() < protos.size()) {
        // there is a circular or unresolvable dependency
        std::string missing;
        for (size_t i = 0; i < protos.size(); ++i) {
            if (!files[i].built) {
                if (!missing.empty()) {
                    missing += ", ";
                }
                missing += protos[i].name();
            }
        }
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "unresolvable dependencies for: %s", missing.c_str());
        return -1;
    }
    return 0;
}

const google::protobuf::DescriptorPool* QoreProtobufSchema::getPool() const {
    assert(standalone_pool);
    return standalone_pool.get();
}

const google::protobuf::Descriptor* QoreProtobufSchema::findMessageDescriptor(const char* type,
        ExceptionSink* xsink) const {
    assert(file_desc);
    const google::protobuf::DescriptorPool* pool = getPool();
    const bool possible = !ProtobufHelper::isNoSymbol(type);
    const google::protobuf::Descriptor* desc = possible ? pool->FindMessageTypeByName(type) : nullptr;
    if (!desc && possible) {
        // Try prepending the package name
        std::string pkg(file_desc->package());
        if (!pkg.empty()) {
            desc = pool->FindMessageTypeByName(pkg + "." + type);
        }
    }
    if (!desc) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR", "message type '%s' not found in schema", type);
    }
    return desc;
}

//! Returns the lowest number of a field in the oneof of a field, or 0 if it is in none
static int get_oneof_number(const google::protobuf::FieldDescriptor* field) {
    const google::protobuf::OneofDescriptor* oneof = field->containing_oneof();
    if (!oneof) {
        return 0;
    }
    int rv = oneof->field(0)->number();
    for (int i = 1, e = oneof->field_count(); i < e; ++i) {
        rv = std::min(rv, oneof->field(i)->number());
    }
    return rv;
}

//! Returns true if two message types have fields with the same numbers, names (also in JSON), types and oneofs
static bool has_same_fields(const google::protobuf::Descriptor* a, const google::protobuf::Descriptor* b) {
    if (a == b) {
        return true;
    }
    if (a->field_count() != b->field_count()) {
        return false;
    }
    for (int i = 0, e = a->field_count(); i < e; ++i) {
        const google::protobuf::FieldDescriptor* fa = a->field(i);
        const google::protobuf::FieldDescriptor* fb = b->FindFieldByNumber(fa->number());
        if (!fb || fa->name() != fb->name() || fa->json_name() != fb->json_name() || fa->type() != fb->type()
                || fa->is_repeated() != fb->is_repeated() || fa->is_map() != fb->is_map()
                || get_oneof_number(fa) != get_oneof_number(fb)) {
            return false;
        }
        // protobuf takes an enum with the name of a type with a JSON format of its own for that type
        if (fa->enum_type() && fa->enum_type()->full_name() != fb->enum_type()->full_name()) {
            return false;
        }
        if (fa->is_map()) {
            // the type of a map field has a key and a value, which is no map itself
            if (!has_same_fields(fa->message_type(), fb->message_type())) {
                return false;
            }
        } else if (fa->message_type() && fa->message_type()->full_name() != fb->message_type()->full_name()) {
            return false;
        }
    }
    return true;
}

//! Returns true if protobuf has a JSON format of its own for all types with the name of the given one
/** This includes names that protobuf has no types for, such as google.protobuf.String.  A google.protobuf.ListValue is
    not one of them, as protobuf handles it only as the type of a field
*/
template <typename T>
static bool is_json_type(const T* desc) {
    static constexpr char Prefix[] = "google.protobuf.";
    const auto& name = desc->full_name();
    if (name.compare(0, sizeof(Prefix) - 1, Prefix)) {
        return false;
    }
    for (const char* type : {
        "Any", "Bool", "BoolValue", "Bytes", "BytesValue", "Double", "DoubleValue", "Duration", "FieldMask", "Float",
        "FloatValue", "Int32", "Int32Value", "Int64", "Int64Value", "String", "StringValue", "Struct", "Timestamp",
        "UInt32", "UInt32Value", "UInt64", "UInt64Value", "Value",
    }) {
        if (!name.compare(sizeof(Prefix) - 1, std::string::npos, type)) {
            return true;
        }
    }
    return false;
}

//! Returns protobuf's own definition of a type that it converts to JSON in a special way, or nullptr
static const google::protobuf::Descriptor* get_json_type(const google::protobuf::Descriptor* desc) {
    static constexpr char Prefix[] = "google.protobuf.";
    const auto& name = desc->full_name();
    if (name.compare(0, sizeof(Prefix) - 1, Prefix)) {
        return nullptr;
    }
#ifndef QORE_PROTOBUF_V22_PLUS
    // the first names of the types with one value: protobuf before v22 writes them in the same way
    for (const google::protobuf::Descriptor* type : {
        google::protobuf::BoolValue::descriptor(),
        google::protobuf::BytesValue::descriptor(),
        google::protobuf::DoubleValue::descriptor(),
        google::protobuf::FloatValue::descriptor(),
        google::protobuf::Int32Value::descriptor(),
        google::protobuf::Int64Value::descriptor(),
        google::protobuf::StringValue::descriptor(),
        google::protobuf::UInt32Value::descriptor(),
        google::protobuf::UInt64Value::descriptor(),
    }) {
        if (name + "Value" == type->full_name()) {
            return type;
        }
    }
#endif
    for (const google::protobuf::Descriptor* type : {
        google::protobuf::Any::descriptor(),
        google::protobuf::BoolValue::descriptor(),
        google::protobuf::BytesValue::descriptor(),
        google::protobuf::DoubleValue::descriptor(),
        google::protobuf::Duration::descriptor(),
        google::protobuf::FieldMask::descriptor(),
        google::protobuf::FloatValue::descriptor(),
        google::protobuf::Int32Value::descriptor(),
        google::protobuf::Int64Value::descriptor(),
        google::protobuf::ListValue::descriptor(),
        google::protobuf::StringValue::descriptor(),
        google::protobuf::Struct::descriptor(),
        google::protobuf::Timestamp::descriptor(),
        google::protobuf::UInt32Value::descriptor(),
        google::protobuf::UInt64Value::descriptor(),
        google::protobuf::Value::descriptor(),
    }) {
        if (name == type->full_name()) {
            return type;
        }
    }
    return nullptr;
}

//! Returns true if protobuf takes a type of a message for another one in JSON
/** protobuf writes some types of its own in a special way, which it finds by their names, and expects the fields of its
    own definitions: with others it can fail to end, or take the data of one field for that of another (qore#9716)
*/
static bool has_wrong_json_type(const google::protobuf::Descriptor* desc) {
    const google::protobuf::Descriptor* type = get_json_type(desc);
    return type && !has_same_fields(desc, type);
}

//! Returns true if a message type can have google.protobuf.FieldMask values in JSON, not counting contained types
static bool has_field_mask(const google::protobuf::Descriptor* desc) {
    if (desc->full_name() == "google.protobuf.FieldMask") {
        return true;
    }
    // protobuf compares only the names of the types, so it takes an object for an enum with such a name for a message
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        const google::protobuf::EnumDescriptor* type = desc->field(i)->enum_type();
        if (type && is_json_type(type)) {
            return true;
        }
    }
    return false;
}

//! Calls a check for the fields of a message type until it returns true; returns false if it does so for no field
/** The extensions of the type are fields too: from protobuf 22, they are converted from and to JSON
*/
template <typename F>
static bool check_json_fields(const google::protobuf::Descriptor* desc,
        [[maybe_unused]] const google::protobuf::DescriptorPool* pool, F check) {
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        if (check(desc->field(i))) {
            return true;
        }
    }
#ifdef QORE_PROTOBUF_V22_PLUS
    if (desc->extension_range_count()) {
        std::vector<const google::protobuf::FieldDescriptor*> extensions;
        pool->FindAllExtensions(desc, &extensions);
        return std::any_of(extensions.begin(), extensions.end(), check);
    }
#endif
    return false;
}

//! Returns true if protobuf cannot write a message type as JSON because of the name of the type of an enum field
/** protobuf 22+ takes an enum with the name google.protobuf.Value for the message type with this name when it writes a
    field, also one that is not set, and ends the process
*/
static bool has_unwritable_enum([[maybe_unused]] const google::protobuf::Descriptor* desc,
        [[maybe_unused]] const google::protobuf::DescriptorPool* pool) {
#ifdef QORE_PROTOBUF_V22_PLUS
    return check_json_fields(desc, pool, [](const google::protobuf::FieldDescriptor* field) -> bool {
        // the values of a map are a field of the type of its entries
        const google::protobuf::EnumDescriptor* type
            = (field->is_map() ? field->message_type()->map_value() : field)->enum_type();
        return type && type->full_name() == "google.protobuf.Value";
    });
#else
    return false;
#endif
}

//! Returns true if a schema has another definition of a message type under the same name
/** A schema made from descriptors can define a type that protobuf has too, and a message type that was built before has
    the type of protobuf then.  protobuf finds the types by their names when it converts messages from and to JSON, so
    it would use another type than the message has (qore#9716).  A copy with the same fields is no problem
*/
static bool has_other_definition(const google::protobuf::Descriptor* desc,
        const google::protobuf::DescriptorPool* pool) {
    if (desc->file()->pool() == pool) {
        return false;
    }
    const google::protobuf::Descriptor* found = pool->FindMessageTypeByName(desc->full_name());
    return !found || !has_same_fields(desc, found);
}

//! Returns true if a message type has a field of an enum type with the name of a type that has a JSON format of its own
/** When protobuf reads JSON, it compares the name of the type of a field before it looks at the kind of the field.  It
    takes an object given for such an enum for a message, and can use a null pointer for its type then (qore#9716).
    Extensions are not checked here: protobuf before v22 does not read them from JSON, and from v22 only the name
    google.protobuf.Value is a problem in them, which has_unwritable_enum() finds
*/
static bool has_json_type_enum(const google::protobuf::Descriptor* desc) {
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        // the values of a map are a field of the type of its entries
        const google::protobuf::EnumDescriptor* type = desc->field(i)->enum_type();
        if (type && (is_json_type(type) || type->full_name() == "google.protobuf.ListValue")) {
            return true;
        }
    }
    return false;
}

//! Returns true if protobuf takes a message field for one of the enum google.protobuf.NullValue when it reads JSON
/** From protobuf 36, the parser goes by the name of a field's type alone to tell if a null sets an enum: with a message
    type of this name, it sets an enum in a message field and ends the process.  Up to protobuf 35, it looks at the kind
    of the field first (qore#9716)
*/
static bool has_null_type_message([[maybe_unused]] const google::protobuf::Descriptor* desc,
        [[maybe_unused]] const google::protobuf::DescriptorPool* pool) {
#ifdef QORE_PROTOBUF_V36_PLUS
    return check_json_fields(desc, pool, [](const google::protobuf::FieldDescriptor* field) -> bool {
        // the values of a map are a field of the type of its entries; the name of the type of a group is not used
        return field->type() == google::protobuf::FieldDescriptor::TYPE_MESSAGE
            && field->message_type()->full_name() == "google.protobuf.NullValue";
    });
#else
    return false;
#endif
}

//! Returns a registered message type whose name is that of an element of the file that is no message type, or nullptr
/** The pool of a schema made from descriptors has the types that are registered in the process, those of protobuf and
    of other code, except where the schema has an element with the name of one.  A google.protobuf.Any value can name
    each of these types.  protobuf finds the types of their fields by name then and uses the result without a check: it
    is a null pointer if the name is that of an enum or a package, for example (qore#9716).

    count is the number of names checked so far in all files.  An exception is raised, and nullptr returned, if the
    operation is canceled
*/
static const google::protobuf::Descriptor* get_hidden_type(const google::protobuf::FileDescriptor* file,
        size_t& count, ExceptionSink* xsink) {
    const google::protobuf::Descriptor* rv = nullptr;
    // returns true to end the search: the name is that of a registered message type, or the operation was canceled
    // a name is a std::string or, from protobuf 30, a std::string_view
    auto check = [&rv, &count, xsink] (const auto& name) -> bool {
        if (!(++count % 1024) && qore_check_cancel(xsink, "checking the names of a protobuf schema")) {
            return true;
        }
        rv = google::protobuf::DescriptorPool::generated_pool()->FindMessageTypeByName(name);
        return rv;
    };
    // for an enum and its values
    auto check_enum = [&check] (const google::protobuf::EnumDescriptor* type) -> bool {
        bool found = check(type->full_name());
        for (int i = 0, e = type->value_count(); i < e && !found; ++i) {
            found = check(type->value(i)->full_name());
        }
        return found;
    };

    // the package and the packages that it is in
    const std::string package(file->package());
    for (size_t pos = package.size(); pos && pos != std::string::npos; pos = package.rfind('.', pos - 1)) {
        if (check(package.substr(0, pos))) {
            return rv;
        }
    }
    for (int i = 0, e = file->enum_type_count(); i < e; ++i) {
        if (check_enum(file->enum_type(i))) {
            return rv;
        }
    }
    for (int i = 0, e = file->extension_count(); i < e; ++i) {
        if (check(file->extension(i)->full_name())) {
            return rv;
        }
    }
    for (int i = 0, e = file->service_count(); i < e; ++i) {
        const google::protobuf::ServiceDescriptor* service = file->service(i);
        if (check(service->full_name())) {
            return rv;
        }
        for (int j = 0, f = service->method_count(); j < f; ++j) {
            if (check(service->method(j)->full_name())) {
                return rv;
            }
        }
    }
    std::vector<const google::protobuf::Descriptor*> types;
    for (int i = 0, e = file->message_type_count(); i < e; ++i) {
        types.push_back(file->message_type(i));
    }
    while (!types.empty()) {
        const google::protobuf::Descriptor* type = types.back();
        types.pop_back();
        for (int i = 0, e = type->field_count(); i < e; ++i) {
            if (check(type->field(i)->full_name())) {
                return rv;
            }
        }
        for (int i = 0, e = type->oneof_decl_count(); i < e; ++i) {
            if (check(type->oneof_decl(i)->full_name())) {
                return rv;
            }
        }
        for (int i = 0, e = type->extension_count(); i < e; ++i) {
            if (check(type->extension(i)->full_name())) {
                return rv;
            }
        }
        for (int i = 0, e = type->enum_type_count(); i < e; ++i) {
            if (check_enum(type->enum_type(i))) {
                return rv;
            }
        }
        for (int i = 0, e = type->nested_type_count(); i < e; ++i) {
            types.push_back(type->nested_type(i));
        }
    }
    return nullptr;
}

//! Returns true if protobuf cannot write a field as JSON because it is a group
/** Before v22, protobuf writes a group as null and then the fields in it as fields of the message that has the group
    (qore#9716)
*/
static bool is_json_group([[maybe_unused]] const google::protobuf::FieldDescriptor* field) {
#ifdef QORE_PROTOBUF_V22_PLUS
    return false;
#else
    return field->type() == google::protobuf::FieldDescriptor::TYPE_GROUP;
#endif
}

//! Returns true if a message type has a field that is a group, not counting extensions
static bool has_json_group(const google::protobuf::Descriptor* desc) {
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        if (is_json_group(desc->field(i))) {
            return true;
        }
    }
    return false;
}

//! Returns the message types that the fields of a message type and its extension fields have
static std::vector<const google::protobuf::Descriptor*> get_contained_types(const google::protobuf::Descriptor* desc,
        const google::protobuf::DescriptorPool* pool) {
    std::vector<const google::protobuf::Descriptor*> rv;
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        // the type of a map field is a message type with a key and a value
        if (const google::protobuf::Descriptor* t = desc->field(i)->message_type()) {
            rv.push_back(t);
        }
    }
    if (desc->extension_range_count()) {
        std::vector<const google::protobuf::FieldDescriptor*> extensions;
        pool->FindAllExtensions(desc, &extensions);
        for (const google::protobuf::FieldDescriptor* field : extensions) {
            if (const google::protobuf::Descriptor* t = field->message_type()) {
                rv.push_back(t);
            }
        }
    }
    return rv;
}

int QoreProtobufSchema::checkSchema(const std::vector<const google::protobuf::FileDescriptor*>& roots,
        const SchemaContents& contents, ExceptionSink* xsink) const {
    if (!contents.groups) {
        return 0;
    }
    // protobuf 30+ ends the process if is_map() is called for a group with the type of a map entry, and protobuf never
    // ends when it creates a message with such a group
    std::string group;
    auto check_field = [&group](const google::protobuf::FieldDescriptor* field) {
        if (field->type() == google::protobuf::FieldDescriptor::TYPE_GROUP && group.empty()
                && field->message_type()->options().map_entry()) {
            group = std::string(field->full_name());
        }
    };
    // all types of the files of the schema and of the files that they import
    std::vector<const google::protobuf::FileDescriptor*> files(roots);
    std::unordered_set<const google::protobuf::FileDescriptor*> found(files.begin(), files.end());
    std::vector<const google::protobuf::Descriptor*> types;
    for (size_t i = 0; i < files.size(); ++i) {
        for (int j = 0, e = files[i]->dependency_count(); j < e; ++j) {
            if (found.insert(files[i]->dependency(j)).second) {
                files.push_back(files[i]->dependency(j));
            }
        }
        for (int j = 0, e = files[i]->message_type_count(); j < e; ++j) {
            types.push_back(files[i]->message_type(j));
        }
        for (int j = 0, e = files[i]->extension_count(); j < e; ++j) {
            check_field(files[i]->extension(j));
        }
    }
    // the vector grows while it is read
    for (size_t i = 0; i < types.size(); ++i) {
        if (!((i + 1) % 1024) && qore_check_cancel(xsink, "checking a protobuf schema")) {
            return -1;
        }
        const google::protobuf::Descriptor* type = types[i];
        for (int j = 0, e = type->nested_type_count(); j < e; ++j) {
            types.push_back(type->nested_type(j));
        }
        for (int j = 0, e = type->field_count(); j < e; ++j) {
            check_field(type->field(j));
        }
        for (int j = 0, e = type->extension_count(); j < e; ++j) {
            check_field(type->extension(j));
        }
    }
    if (!group.empty()) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "group '%s' has the type of a map field", group.c_str());
        return -1;
    }
    return 0;
}

//! Returns true if a message of the type itself can miss a required field
/** An extension field can have a message of any type, so a type that can be extended counts as well
*/
static bool can_miss_required_field(const google::protobuf::Descriptor* desc) {
    if (desc->extension_range_count()) {
        return true;
    }
    for (int i = 0, e = desc->field_count(); i < e; ++i) {
        if (desc->field(i)->is_required()) {
            return true;
        }
    }
    return false;
}

// finds the groups of types that contain each other with Tarjan's algorithm, which gives each group after the groups
// that its types contain; it has its own stack, as the types can form a chain of any length
int QoreProtobufSchema::createPrototypes(const google::protobuf::Descriptor* desc, ExceptionSink* xsink) const {
    if (prototypes.count(desc)) {
        return 0;
    }

    struct Node {
        size_t index;
        size_t low;
        PrototypeInfo info;
    };
    struct Step {
        const google::protobuf::Descriptor* desc;
        std::vector<const google::protobuf::Descriptor*> contained;
        size_t next = 0;
    };
    const google::protobuf::DescriptorPool* pool = getPool();
    // the types that were found and have no prototype yet
    std::unordered_map<const google::protobuf::Descriptor*, Node> nodes;
    std::vector<const google::protobuf::Descriptor*> group;
    std::vector<Step> steps;
    size_t count = 0;

    auto add = [&](const google::protobuf::Descriptor* d) {
        const bool any = d->full_name() == "google.protobuf.Any";
        const bool bad = has_json_type_enum(d) || has_null_type_message(d, pool) || has_unwritable_enum(d, pool)
            || has_wrong_json_type(d) || has_other_definition(d, pool);
        nodes.emplace(d, Node{count, count, PrototypeInfo{0, any, any || bad || has_json_group(d), bad,
            can_miss_required_field(d), has_field_mask(d)}});
        ++count;
        group.push_back(d);
        steps.push_back(Step{d, get_contained_types(d, pool)});
    };
    add(desc);
    while (!steps.empty()) {
        Step& step = steps.back();
        Node& node = nodes.at(step.desc);
        if (step.next < step.contained.size()) {
            const google::protobuf::Descriptor* t = step.contained[step.next++];
            auto done = prototypes.find(t);
            if (done != prototypes.end()) {
                node.info.add(done->second);
                continue;
            }
            auto i = nodes.find(t);
            if (i != nodes.end()) {
                // a type that is being handled: both are in the same group
                node.low = std::min(node.low, i->second.index);
                continue;
            }
            if (!(count % 256) && qore_check_cancel(xsink, "creating protobuf message prototypes")) {
                return -1;
            }
            add(t);
            continue;
        }

        const google::protobuf::Descriptor* d = step.desc;
        const Node n = node;
        steps.pop_back();
        if (n.low != n.index) {
            // in the group of a type that was found before this one
            Node& parent = nodes.at(steps.back().desc);
            parent.low = std::min(parent.low, n.low);
            parent.info.add(n.info);
            continue;
        }

        // all types that the group contains have prototypes: protobuf calls itself for the types of the group only
        const auto first = std::find(group.rbegin(), group.rend(), d).base() - 1;
        const size_t size = group.end() - first;
        if (check_stack_for(PrototypeStackReserve + size * PrototypeStack, "creating the prototypes of protobuf "
                "message types", xsink)) {
            return -1;
        }
        for (auto i = first; i != group.end(); ++i) {
            if (!factory->GetPrototype(*i)) {
                xsink->raiseException("PROTOBUF-ERROR", "failed to create prototype for message type '%s'",
                    std::string((*i)->full_name()).c_str());
                return -1;
            }
        }
        const PrototypeInfo info{n.info.depth + size, n.info.any, n.info.check_json, n.info.bad_json,
            n.info.required, n.info.field_mask};
        for (auto i = first; i != group.end(); ++i) {
            prototypes.emplace(*i, info);
            nodes.erase(*i);
        }
        group.erase(first, group.end());
        if (!steps.empty()) {
            nodes.at(steps.back().desc).info.add(info);
        }
    }
    return 0;
}

const google::protobuf::Message* QoreProtobufSchema::getPrototype(
        const google::protobuf::Descriptor* desc, ExceptionSink* xsink, const PrototypeInfo** info) const {
    assert(factory);
    {
        AutoLocker al(prototype_lock);
        if (createPrototypes(desc, xsink)) {
            return nullptr;
        }
        if (info) {
            *info = &prototypes.at(desc);
        }
    }
    return factory->GetPrototype(desc);
}

int QoreProtobufSchema::checkJson(const google::protobuf::Descriptor* desc, const PrototypeInfo& info, bool parse,
        ExceptionSink* xsink) const {
    // for a type of protobuf itself that the schema does not have, protobuf uses only its own types
    parse = parse && desc->file()->pool() == getPool();
    if (parse && info.bad_json) {
        return raiseJsonTypeError(desc, xsink);
    }
    if (!info.any) {
        return check_message_stack(xsink);
    }
    AutoLocker al(prototype_lock);
    if (!json_depth) {
        // a google.protobuf.Any value can name any type of the schema
        std::vector<const google::protobuf::FileDescriptor*> files(file_descs);
        if (files.empty()) {
            files.push_back(file_desc);
        }
        std::unordered_set<const google::protobuf::FileDescriptor*> found(files.begin(), files.end());
        std::vector<const google::protobuf::Descriptor*> types;
        const google::protobuf::Descriptor* bad = nullptr;
        size_t names = 0;
        for (size_t i = 0; i < files.size(); ++i) {
            const google::protobuf::FileDescriptor* file = files[i];
            // a schema made from text has only its own types
            if (!bad && !schema_database && file->pool() == getPool()) {
                bad = get_hidden_type(file, names, xsink);
                if (*xsink) {
                    return -1;
                }
            }
            for (int j = 0, e = file->dependency_count(); j < e; ++j) {
                if (found.insert(file->dependency(j)).second) {
                    files.push_back(file->dependency(j));
                }
            }
            for (int j = 0, e = file->message_type_count(); j < e; ++j) {
                types.push_back(file->message_type(j));
            }
        }
        size_t depth = 1;
        while (!types.empty()) {
            const google::protobuf::Descriptor* type = types.back();
            types.pop_back();
            if (createPrototypes(type, xsink)) {
                return -1;
            }
            const PrototypeInfo& type_info = prototypes.at(type);
            depth = std::max(depth, type_info.depth);
            if (!bad && type_info.bad_json) {
                bad = type;
            }
            for (int i = 0, e = type->nested_type_count(); i < e; ++i) {
                types.push_back(type->nested_type(i));
            }
        }
        json_depth = depth;
        bad_json_type = bad;
    }
    if (parse && bad_json_type) {
        return raiseJsonTypeError(bad_json_type, xsink);
    }
    return check_stack_for(MessageStackReserve + AnyStackReserve + json_depth * PrototypeStack, "converting a protobuf "
        "message with google.protobuf.Any values from or to JSON", xsink);
}

int QoreProtobufSchema::raiseJsonTypeError(const google::protobuf::Descriptor* desc, ExceptionSink* xsink) {
    const std::string name(desc->full_name());
    xsink->raiseException("PROTOBUF-JSON-ERROR", "message type '%s' cannot be converted from or to JSON: the type, or "
        "a type that it can contain, does not have the same fields as the type that protobuf uses for its name, or an "
        "enum or another element of the schema has the name of a type of protobuf",
        name.c_str());
    return -1;
}

const QoreProtobufSchema::PrototypeInfo* QoreProtobufSchema::JsonCheck::getInfo(
        const google::protobuf::Descriptor* desc, ExceptionSink* xsink) {
    auto i = types.find(desc);
    if (i == types.end()) {
        AutoLocker al(schema.prototype_lock);
        if (schema.createPrototypes(desc, xsink)) {
            return nullptr;
        }
        // the entries are never changed or removed
        i = types.emplace(desc, &schema.prototypes.at(desc)).first;
    }
    return i->second;
}

const google::protobuf::Descriptor* QoreProtobufSchema::JsonCheck::findType(const google::protobuf::Descriptor* any,
        const std::string& url) {
#ifdef QORE_PROTOBUF_V22_PLUS
    const google::protobuf::DescriptorPool* p = any->file()->pool();
#else
    (void)any;
    const google::protobuf::DescriptorPool* p = pool;
#endif
    if (type_pool != p || type_url != url) {
        type = p->FindMessageTypeByName(url.substr(url.rfind('/') + 1));
        type_url = url;
        type_pool = p;
    }
    return type;
}

//! Checks a message that was read from a google.protobuf.Any value before protobuf writes it as JSON
/** protobuf 22+ ends the process for a google.protobuf.Value without a value there

    @return 0 for OK, -1 if an exception was raised
*/
static int check_any_value([[maybe_unused]] const google::protobuf::Message& msg,
        [[maybe_unused]] ExceptionSink* xsink) {
#ifdef QORE_PROTOBUF_V22_PLUS
    if (msg.GetDescriptor()->full_name() == "google.protobuf.Value") {
        // unknown fields are not listed
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        msg.GetReflection()->ListFields(msg, &fields);
        if (fields.empty()) {
            xsink->raiseException("PROTOBUF-JSON-ERROR", "the google.protobuf.Value message in a google.protobuf.Any "
                "message has no value");
            return -1;
        }
    }
#endif
    return 0;
}

//! Raises the exception for a google.protobuf.Any value that is no message of its type; returns -1
static int raise_any_error(const google::protobuf::Descriptor* type, ExceptionSink* xsink) {
    xsink->raiseException("PROTOBUF-JSON-ERROR", "the value of a google.protobuf.Any message cannot be parsed as "
        "message type '%s'", std::string(type->full_name()).c_str());
    return -1;
}

int QoreProtobufSchema::prepareJson(google::protobuf::Message& msg, const PrototypeInfo& info,
        ExceptionSink* xsink) const {
    if (!info.check_json) {
        return 0;
    }
    JsonCheck check(*this, msg.GetDescriptor()->file()->pool());
    return prepareJson(msg, 0, info, check, xsink);
}

int QoreProtobufSchema::prepareJson(google::protobuf::Message& msg, int depth, const PrototypeInfo& info,
        JsonCheck& check, ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = msg.GetDescriptor();
    if (info.bad_json && (has_wrong_json_type(desc) || has_other_definition(desc, check.pool)
            || has_unwritable_enum(desc, check.pool))) {
        return raiseJsonTypeError(desc, xsink);
    }
    if (depth > ProtobufHelper::MaxNesting) {
        xsink->raiseException("PROTOBUF-DEPTH-ERROR", "message type '%s' is nested more than %d levels deep, including "
            "the messages in google.protobuf.Any values; deeper messages cannot be converted to JSON",
            std::string(desc->full_name()).c_str(), ProtobufHelper::MaxNesting);
        return -1;
    }
    if (q_check_stack(xsink) || qore_check_cancel(xsink, "converting a protobuf message to JSON")) {
        return -1;
    }

    const google::protobuf::Reflection* refl = msg.GetReflection();
    if (desc->full_name() == "google.protobuf.Any") {
        const google::protobuf::FieldDescriptor* url = desc->FindFieldByNumber(1);
        const google::protobuf::FieldDescriptor* value = desc->FindFieldByNumber(2);
        std::string buf;
        const std::string name = refl->GetString(msg, url);
        if (ProtobufHelper::isNoSymbol(name)) {
            xsink->raiseException("PROTOBUF-JSON-ERROR", "the name of the type of a google.protobuf.Any message has "
                "more than %zu parts", ProtobufHelper::MaxSymbolParts);
            return -1;
        }
        // protobuf raises the error for a type that is not known
        const google::protobuf::Descriptor* type = check.findType(desc, name);
        if (!type) {
            return 0;
        }
        const PrototypeInfo* contained_info = check.getInfo(type, xsink);
        if (!contained_info) {
            return -1;
        }
        if (refl->GetStringReference(msg, value, &buf).empty()) {
            // protobuf 22+ uses the fields of the type also for an empty value, and ends the process if a type with a
            // JSON format of its own does not have them; earlier versions write only the name of the type
            if (contained_info->bad_json && (has_wrong_json_type(type) || has_other_definition(type, check.pool)
                    || has_unwritable_enum(type, check.pool))) {
                return raiseJsonTypeError(type, xsink);
            }
            // the message is one without fields
            return check_any_value(*factory->GetPrototype(type), xsink);
        }
        const google::protobuf::Message* proto = factory->GetPrototype(type);
        if (!contained_info->check_json) {
            // protobuf before v22 reads the value without a check of its data, and never ends for bad packed data
            std::unique_ptr<google::protobuf::Message> parsed(proto->New());
            if (!parsed->ParsePartialFromString(refl->GetStringReference(msg, value, &buf))) {
                return raise_any_error(type, xsink);
            }
            return check_any_value(*parsed, xsink);
        }
        // the value is moved out of the message and freed when it was parsed: a message has a copy of all values in it
        std::unique_ptr<google::protobuf::Message> any(msg.New());
        refl->Swap(&msg, any.get());
        std::unique_ptr<google::protobuf::Message> contained(proto->New());
        if (!contained->ParsePartialFromString(refl->GetStringReference(*any, value, &buf))) {
            return raise_any_error(type, xsink);
        }
        any.reset();
        if (check_any_value(*contained, xsink) || prepareJson(*contained, depth + 1, *contained_info, check, xsink)) {
            return -1;
        }
        // protobuf writes each occurrence of a field that is more than once in the value, and only the last one was
        // checked: the value is replaced by the message that was checked
        refl->SetString(&msg, url, name);
        refl->SetString(&msg, value, contained->SerializePartialAsString());
        return 0;
    }

    std::vector<const google::protobuf::FieldDescriptor*> fields;
    refl->ListFields(msg, &fields);
    for (const google::protobuf::FieldDescriptor* field : fields) {
        if (field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE) {
            continue;
        }
        if (is_json_group(field)) {
            const std::string name(field->full_name());
            xsink->raiseException("PROTOBUF-JSON-ERROR", "group '%s' cannot be converted to JSON: the protobuf library "
                "that the module was built with (before v22) does not support groups in JSON", name.c_str());
            return -1;
        }
        const PrototypeInfo* field_info = check.getInfo(field->message_type(), xsink);
        if (!field_info) {
            return -1;
        }
        if (!field_info->check_json) {
            continue;
        }
        if (!field->is_repeated()) {
            if (prepareJson(*refl->MutableMessage(&msg, field, factory.get()), depth + 1, *field_info, check, xsink)) {
                return -1;
            }
            continue;
        }
        for (int i = 0, e = refl->FieldSize(msg, field); i < e; ++i) {
            if (prepareJson(*refl->MutableRepeatedMessage(&msg, field, i), depth + 1, *field_info, check, xsink)) {
                return -1;
            }
        }
    }
    return 0;
}

QoreHashNode* QoreProtobufSchema::buildServiceInfo(
        const google::protobuf::ServiceDescriptor* svc, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> svc_hash(new QoreHashNode(hashdeclProtobufServiceInfo, xsink), xsink);

    svc_hash->setKeyValue("name", new QoreStringNode(std::string(svc->name())), xsink);

    ReferenceHolder<QoreListNode> methods(
        new QoreListNode(hashdeclProtobufMethodInfo->getTypeInfo()), xsink);
    for (int j = 0; j < svc->method_count(); ++j) {
        const google::protobuf::MethodDescriptor* method = svc->method(j);
        ReferenceHolder<QoreHashNode> method_hash(
            new QoreHashNode(hashdeclProtobufMethodInfo, xsink), xsink);

        method_hash->setKeyValue("name", new QoreStringNode(std::string(method->name())), xsink);
        method_hash->setKeyValue("full_path",
            new QoreStringNode(std::string("/") + std::string(svc->full_name()) + "/"
                + std::string(method->name())),
            xsink);
        method_hash->setKeyValue("input_type",
            new QoreStringNode(std::string(method->input_type()->full_name())), xsink);
        method_hash->setKeyValue("output_type",
            new QoreStringNode(std::string(method->output_type()->full_name())), xsink);
        method_hash->setKeyValue("client_streaming", method->client_streaming(), xsink);
        method_hash->setKeyValue("server_streaming", method->server_streaming(), xsink);

        methods->push(method_hash.release(), xsink);
    }

    svc_hash->setKeyValue("methods", methods.release(), xsink);
    return svc_hash.release();
}

QoreListNode* QoreProtobufSchema::getServices(ExceptionSink* xsink) const {
    assert(file_desc);
    ReferenceHolder<QoreListNode> list(new QoreListNode(hashdeclProtobufServiceInfo->getTypeInfo()), xsink);

    if (!file_descs.empty()) {
        // Multi-file descriptor constructor: iterate all files
        for (const auto* fd : file_descs) {
            for (int i = 0; i < fd->service_count(); ++i) {
                QoreHashNode* svc_hash = buildServiceInfo(fd->service(i), xsink);
                if (*xsink) {
                    return nullptr;
                }
                list->push(svc_hash, xsink);
            }
        }
    } else {
        // Single file descriptor
        for (int i = 0; i < file_desc->service_count(); ++i) {
            QoreHashNode* svc_hash = buildServiceInfo(file_desc->service(i), xsink);
            if (*xsink) {
                return nullptr;
            }
            list->push(svc_hash, xsink);
        }
    }

    return list.release();
}

QoreListNode* QoreProtobufSchema::getMessageTypes(ExceptionSink* xsink) const {
    assert(file_desc);
    ReferenceHolder<QoreListNode> list(new QoreListNode(stringTypeInfo), xsink);

    if (!file_descs.empty()) {
        // Multi-file descriptor constructor: iterate all files
        for (const auto* fd : file_descs) {
            for (int i = 0; i < fd->message_type_count(); ++i) {
                list->push(new QoreStringNode(std::string(fd->message_type(i)->full_name())), xsink);
            }
        }
    } else {
        for (int i = 0; i < file_desc->message_type_count(); ++i) {
            list->push(new QoreStringNode(std::string(file_desc->message_type(i)->full_name())), xsink);
        }
    }

    return list.release();
}

QoreHashNode* QoreProtobufSchema::getDefaultMessage(const char* type, ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    const google::protobuf::Message* proto = getPrototype(desc, xsink);
    if (!proto) {
        return nullptr;
    }

    std::unique_ptr<google::protobuf::Message> msg(proto->New());
    return ProtobufHelper::messageToHash(*msg, "ProtobufSchema::getDefaultMessage()", xsink);
}

//! Calls protobuf where it can fail with a debug check, such as its JSON support
/** protobuf has debug checks, which some distributions build into the library; before v22 they throw a C++ exception
    that would end the process, for example for JSON text with another member after "value" in a google.protobuf.Any
    value

    @param call the call
    @param xsink a Qore-language exception is raised here if a debug check fails
    @param err the error code of the exception
    @param action what protobuf cannot do then

    @return 0 for OK, -1 if an exception was raised
*/
template <typename F>
static int call_protobuf(F call, [[maybe_unused]] ExceptionSink* xsink,
        [[maybe_unused]] const char* err = "PROTOBUF-JSON-ERROR",
        [[maybe_unused]] const char* action = "convert the message from or to JSON") {
#ifdef QORE_PROTOBUF_V22_PLUS
    call();
#else
    try {
        call();
    } catch (const google::protobuf::FatalException& e) {
        xsink->raiseException(err, "protobuf cannot %s: %s", action, e.what());
        return -1;
    }
#endif
    return 0;
}

//! The maximum number of arrays and objects in each other in a JSON text; protobuf reads about 100
static constexpr unsigned MaxJsonLevels = 200;

//! Returns true if a JSON text has more than \ref MaxJsonLevels levels
static bool has_too_many_json_levels(const std::string& text) {
    // most texts have too few brackets for so many levels; finding only these is much faster than reading the whole
    // text
    size_t brackets = 0;
    for (char c : {'[', '{'}) {
        for (size_t pos = text.find(c); pos != std::string::npos && brackets <= MaxJsonLevels;
                pos = text.find(c, pos + 1)) {
            ++brackets;
        }
    }
    if (brackets <= MaxJsonLevels) {
        return false;
    }
    unsigned levels = 0;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote) {
            if (c == '\\') {
                ++i;
            } else if (c == quote) {
                quote = 0;
            }
            continue;
        }
        switch (c) {
            case '"':
            case '\'':
                quote = c;
                break;
            case '[':
            case '{':
                if (++levels > MaxJsonLevels) {
                    return true;
                }
                break;
            case ']':
            case '}':
                if (levels) {
                    --levels;
                }
                break;
            default:
                break;
        }
    }
    return false;
}

//! Checks that all required fields of a message are set, as protobuf ends the process if one is not
/** @param msg the message
    @param required if the message can miss a required field (see PrototypeInfo::required)
    @param err the error code
    @param type the name of the type for the error message
    @param xsink Qore-language exceptions are raised here

    @return 0 for OK, -1 if an exception was raised
*/
//! Finds the path of the first unset required field in a message (bounded work and depth, no stderr output)
static bool find_first_missing_required_impl(const google::protobuf::Message& msg, std::string& path,
        size_t& visited, unsigned depth) {
    if (depth > 100 || ++visited > 10000) {
        return false;
    }
    const google::protobuf::Descriptor* desc = msg.GetDescriptor();
    const google::protobuf::Reflection* refl = msg.GetReflection();
    for (int i = 0; i < desc->field_count(); ++i) {
        const google::protobuf::FieldDescriptor* f = desc->field(i);
        if (f->is_required() && !refl->HasField(msg, f)) {
            if (!path.empty()) {
                path += ".";
            }
            path += std::string(f->name());
            return true;
        }
    }
    std::vector<const google::protobuf::FieldDescriptor*> fields;
    refl->ListFields(msg, &fields);
    for (const google::protobuf::FieldDescriptor* f : fields) {
        if (f->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE) {
            continue;
        }
        size_t saved = path.size();
        if (!path.empty()) {
            path += ".";
        }
        if (f->is_extension()) {
            path += "(";
            path += std::string(f->full_name());
            path += ")";
        } else {
            path += std::string(f->name());
        }
        if (f->is_repeated()) {
            int n = refl->FieldSize(msg, f);
            for (int j = 0; j < n; ++j) {
                size_t idx_saved = path.size();
                path += "[" + std::to_string(j) + "]";
                if (find_first_missing_required_impl(refl->GetRepeatedMessage(msg, f, j), path, visited, depth + 1)) {
                    return true;
                }
                path.resize(idx_saved);
                if (visited > 10000) {
                    path.resize(saved);
                    return false;
                }
            }
        } else {
            if (find_first_missing_required_impl(refl->GetMessage(msg, f), path, visited, depth + 1)) {
                return true;
            }
        }
        path.resize(saved);
        if (visited > 10000) {
            return false;
        }
    }
    return false;
}

static bool find_first_missing_required(const google::protobuf::Message& msg, std::string& path) {
    path.clear();
    size_t visited = 0;
    if (!find_first_missing_required_impl(msg, path, visited, 0)) {
        return false;
    }
    if (path.size() > 1000) {
        path.resize(1000);
        path += "...";
    }
    return true;
}

static int check_required(const google::protobuf::Message& msg, bool required, const char* err, const char* type,
        ExceptionSink* xsink) {
    if (required && !msg.IsInitialized()) {
        std::string missing;
        if (find_first_missing_required(msg, missing)) {
            xsink->raiseException(err,
                "message of type '%s' cannot be converted: a required field is not set ('%s')",
                type, missing.c_str());
        } else {
            xsink->raiseException(err, "message of type '%s' cannot be converted: a required field is not set", type);
        }
        return -1;
    }
    return 0;
}

BinaryNode* QoreProtobufSchema::encode(const char* type, const QoreHashNode* data,
        ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    if (check_message_stack(xsink)) {
        return nullptr;
    }

    const PrototypeInfo* info;
    const google::protobuf::Message* proto = getPrototype(desc, xsink, &info);
    if (!proto) {
        return nullptr;
    }

    std::unique_ptr<google::protobuf::Message> msg(proto->New());
    if (!ProtobufHelper::hashToMessage(data, msg.get(), xsink)) {
        return nullptr;
    }

    if (check_required(*msg, info->required, "PROTOBUF-ENCODE-ERROR", type, xsink)) {
        return nullptr;
    }

    // protobuf's own functions cannot be interrupted: the thread is checked before and after the call
    if (qore_check_cancel(xsink, "serializing a protobuf message")) {
        return nullptr;
    }

    // SerializeToString() would check the required fields again in some builds of protobuf
    std::string serialized;
    if (!msg->SerializePartialToString(&serialized)) {
        xsink->raiseException("PROTOBUF-ENCODE-ERROR", "failed to serialize message of type '%s'",
            type);
        return nullptr;
    }

    if (qore_check_cancel(xsink, "encoding a protobuf message")) {
        return nullptr;
    }

    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
    bin->append(serialized.data(), serialized.size());
    return bin.release();
}

QoreHashNode* QoreProtobufSchema::decode(const char* type, const BinaryNode* data,
        ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    if (check_message_stack(xsink)) {
        return nullptr;
    }

    const PrototypeInfo* info;
    const google::protobuf::Message* proto = getPrototype(desc, xsink, &info);
    if (!proto) {
        return nullptr;
    }

    std::unique_ptr<google::protobuf::Message> msg(proto->New());
    if (!msg->ParsePartialFromArray(data->getPtr(), data->size())) {
        xsink->raiseException("PROTOBUF-DECODE-ERROR",
            "failed to parse binary data as message type '%s'", type);
        return nullptr;
    }
    // ParseFromArray() would write the path of each missing field to stderr, for which it needs memory in proportion to
    // the number of the fields and their depth (qore#9716)
    if (info->required && !msg->IsInitialized()) {
        std::string missing;
        if (find_first_missing_required(*msg, missing)) {
            xsink->raiseException("PROTOBUF-DECODE-ERROR",
                "failed to parse binary data as message type '%s': a required field is not set ('%s')",
                type, missing.c_str());
        } else {
            xsink->raiseException("PROTOBUF-DECODE-ERROR",
                "failed to parse binary data as message type '%s': a required field is not set", type);
        }
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(ProtobufHelper::messageToHash(*msg, "ProtobufSchema::decode()", xsink), xsink);
    // a small message is converted without a check
    if (*xsink || qore_check_cancel(xsink, "decoding a protobuf message")) {
        return nullptr;
    }
    return rv.release();
}

QoreStringNode* QoreProtobufSchema::toJson(const char* type, const QoreHashNode* data,
        ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    const PrototypeInfo* info;
    const google::protobuf::Message* proto = getPrototype(desc, xsink, &info);
    if (!proto || checkJson(desc, *info, false, xsink)) {
        return nullptr;
    }

    std::unique_ptr<google::protobuf::Message> msg(proto->New());
    if (!ProtobufHelper::hashToMessage(data, msg.get(), xsink)) {
        return nullptr;
    }

#ifndef QORE_PROTOBUF_V22_PLUS
    // the JSON support of protobuf before v22 leaves extension fields out of the output without an error
    if (const google::protobuf::FieldDescriptor* ext = ProtobufHelper::findSetExtension(*msg, xsink)) {
        xsink->raiseException("PROTOBUF-JSON-ERROR", "extension field '%s' cannot be converted to JSON: the "
            "protobuf library that the module was built with (before v22) does not support extension fields in JSON",
            ProtobufHelper::extensionKey(ext).c_str());
        return nullptr;
    }
    if (*xsink) {
        return nullptr;
    }
#endif

    if (check_required(*msg, info->required, "PROTOBUF-JSON-ERROR", type, xsink)
            || prepareJson(*msg, *info, xsink)) {
        return nullptr;
    }

    if (qore_check_cancel(xsink, "writing a protobuf message as JSON")) {
        return nullptr;
    }

    std::string json;
    google::protobuf::util::JsonPrintOptions opts;
    opts.add_whitespace = false;
#ifdef QORE_PROTOBUF_V22_PLUS
    opts.always_print_fields_with_no_presence = true;
#else
    opts.always_print_primitive_fields = true;
#endif

    decltype(google::protobuf::util::MessageToJsonString(*msg, &json, opts)) status;
    if (call_protobuf([&] { status = google::protobuf::util::MessageToJsonString(*msg, &json, opts); }, xsink)) {
        return nullptr;
    }
    if (!status.ok()) {
        xsink->raiseException("PROTOBUF-JSON-ERROR", "failed to convert message to JSON: %s",
            status.ToString().c_str());
        return nullptr;
    }

    if (qore_check_cancel(xsink, "returning a protobuf message as JSON")) {
        return nullptr;
    }

    // libprotobuf writes JSON as UTF-8 text
    return new QoreStringNode(json.data(), json.size(), QCS_UTF8);
}

#ifndef QORE_PROTOBUF_V22_PLUS
//! Checks the size that the google.protobuf.FieldMask values in a JSON text can have in memory
/** protobuf before v22 supports groups in the text of a mask: "a(b,c)" stands for "a.b,a.c".  It copies the path of the
    open groups for each parenthesis and comma, so a short text can need memory in proportion to the square of its size.

    The text is read with the rules of protobuf, which accepts more than JSON (single quotes, keys without quotes).  The
    limit is for the strings that are masks.  These are looked for only if all strings together would exceed the limit
    as masks; then a text that does not have the format of the message type raises an exception, and so does each text
    of a type with an unusual definition (see isOrdinary()).  A text with a syntax error is checked up to the error at
    least, as protobuf converts the values before it.
*/
class FieldMaskCheck {
public:
    DLLLOCAL FieldMaskCheck(const std::string& text) : text(text), limit(FieldMaskReserve
            + text.size() * FieldMaskFactor) {
    }

    //! Checks the names of the types of google.protobuf.Any values
    /** protobuf before v22 looks up each prefix of a name that it does not find

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkTypeNames(ExceptionSink* xsink) const {
        // almost no text needs to be read
        if (count_dots(text) < ProtobufHelper::MaxSymbolParts && text.find("\\u") == std::string::npos) {
            return 0;
        }
        std::string str;
        // the last string is "@type", and nothing but white space and a colon came after it
        bool type = false;
        for (size_t i = 0, e = text.size(); i < e; ++i) {
            const char c = text[i];
            if (c == '"' || c == '\'') {
                if (!getString(i, str)) {
                    return 0;
                }
                if (type && ProtobufHelper::isNoSymbol(str)) {
                    xsink->raiseException("PROTOBUF-JSON-ERROR", "the name of the type of a google.protobuf.Any "
                        "message has more than %zu parts", ProtobufHelper::MaxSymbolParts);
                    return -1;
                }
                type = str == "@type";
            } else if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || isTokenChar(c)) {
                type = false;
            }
        }
        return 0;
    }

    //! Checks the text as a value of the given type
    /** @param desc the type of the message
        @param xsink Qore-language exceptions are raised here

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int check(const google::protobuf::Descriptor* desc, ExceptionSink* xsink) {
        // without a group protobuf copies each character once
        if (text.find('(') == std::string::npos && text.find("\\u") == std::string::npos) {
            return 0;
        }
        // almost all texts are below the limit even if each string is a mask
        addStrings();
        if (copied <= limit) {
            return 0;
        }
        copied = 0;
        pool = desc->file()->pool();
        bool valid = isOrdinary(desc);
        if (valid) {
            // the type of a google.protobuf.Any value can come after its other members
            findTypes();
            valid = addMasks(desc);
            if (valid && copied <= limit) {
                return 0;
            }
        }
        if (unusual) {
            xsink->raiseException("PROTOBUF-JSON-ERROR", "the JSON text cannot be converted: the paths of the "
                "google.protobuf.FieldMask values could have more than " QLLD " bytes; the values cannot be told from "
                "other strings because of the definition of message type '%s'", static_cast<int64>(limit),
                std::string(unusual->full_name()).c_str());
        } else if (valid) {
            xsink->raiseException("PROTOBUF-JSON-ERROR", "the JSON text cannot be converted: the paths of the "
                "google.protobuf.FieldMask values would have more than " QLLD " bytes", static_cast<int64>(limit));
        } else {
            xsink->raiseException("PROTOBUF-JSON-ERROR", "the JSON text cannot be converted: it does not have the "
                "format of message type '%s', and the paths of google.protobuf.FieldMask values in it could have more "
                "than " QLLD " bytes", std::string(desc->full_name()).c_str(), static_cast<int64>(limit));
        }
        return -1;
    }

private:
    //! The type that a value must have
    struct Expected {
        //! nullptr for the types that are not messages
        const google::protobuf::Descriptor* desc = nullptr;
        //! the value is an object whose members have the type
        bool map = false;
        bool repeated = false;
        //! null is a value of the type; for the other types it is the same as no value
        bool null = false;
        const google::protobuf::OneofDescriptor* oneof = nullptr;
    };
    //! The fields of a type by the names that protobuf accepts
    typedef std::unordered_map<std::string, Expected> fields_t;
    //! An open object or array
    struct Level {
        //! the position in the text
        size_t pos;
        //! the number of open arrays in an array that have elements of the same type
        size_t arrays;
        bool object;
        //! the next string of an object is a key
        bool key;
        //! the object can have the key "@type", which is not a field
        bool any;
        //! the type of the elements, or of the members if there are no fields
        Expected all;
        //! the members of a message
        const fields_t* fields;
    };

    const std::string& text;
    const size_t limit;
    //! the pool of the message type, in which protobuf finds all other types by their names
    const google::protobuf::DescriptorPool* pool = nullptr;
    //! the number of bytes that protobuf copies
    size_t copied = 0;
    //! the positions of the values of the keys "@type" by the positions of the objects; 0 if there is more than one
    std::unordered_map<size_t, size_t> any_types;
    //! the types that isOrdinary() has seen
    std::unordered_set<const google::protobuf::Descriptor*> ordinary;
    //! a type for which isOrdinary() returned false
    const google::protobuf::Descriptor* unusual = nullptr;
    std::map<std::pair<const google::protobuf::Descriptor*, bool>, fields_t> types;
    //! the members of an empty object
    const fields_t no_fields;
    //! the oneofs that have a member already, by the positions of the open objects
    std::set<std::pair<size_t, const google::protobuf::OneofDescriptor*>> oneofs;
    //! the sizes of the paths of the open groups
    std::vector<size_t> groups;

    //! Returns the type that protobuf uses for the type of a field, or nullptr
    /** A type that was built before the schema defined another one with its name has fields of protobuf's own types,
        and these types are in another pool than the types that a google.protobuf.Any value of them can name
    */
    DLLLOCAL const google::protobuf::Descriptor* getType(const google::protobuf::Descriptor* desc) const {
        return !desc || desc->file()->pool() == pool ? desc : pool->FindMessageTypeByName(desc->full_name());
    }

    //! Returns true if protobuf finds the fields of a message type and of all types in it by their usual names
    /** Fields can have any names in JSON, also names of other fields or none, and a schema can define types with names
        that protobuf handles in a special way.  protobuf can use another field or another level of the message than the
        text seems to have then
    */
    DLLLOCAL bool isOrdinary(const google::protobuf::Descriptor* desc) {
        std::vector<const google::protobuf::Descriptor*> list(1, desc);
        while (!list.empty()) {
            desc = list.back();
            list.pop_back();
            if (!ordinary.insert(desc).second) {
                continue;
            }
            if (!hasOrdinaryFields(desc)) {
                unusual = desc;
                return false;
            }
            for (int i = 0, e = desc->field_count(); i < e; ++i) {
                if (const google::protobuf::Descriptor* type = getType(desc->field(i)->message_type())) {
                    list.push_back(type);
                }
            }
        }
        return true;
    }

    DLLLOCAL static bool hasOrdinaryFields(const google::protobuf::Descriptor* desc) {
        const bool null_type = isType(desc, "NullValue");
        if (null_type || (is_json_type(desc) && !get_json_type(desc))) {
            return false;
        }
        const bool value_type = isType(desc, "Value");
        std::unordered_map<std::string, int> names;
        for (int i = 0, e = desc->field_count(); i < e; ++i) {
            const google::protobuf::FieldDescriptor* field = desc->field(i);
            const std::string json_name = getJsonName(field->name());
            if (is_json_group(field) || json_name.empty() || field->json_name() != json_name
                    || names.emplace(json_name, i).first->second != i
                    || names.emplace(field->name(), i).first->second != i) {
                return false;
            }
            if (const google::protobuf::EnumDescriptor* type = field->enum_type()) {
                if (is_json_type(type) || type->full_name() == "google.protobuf.ListValue"
                        || (value_type && type->full_name() != "google.protobuf.NullValue")) {
                    return false;
                }
            }
        }
        return true;
    }

    //! Returns the name that protobuf gives a field in JSON if the schema gives none
    DLLLOCAL static std::string getJsonName(const std::string& name) {
        std::string rv;
        bool upper = false;
        for (char c : name) {
            if (c == '_') {
                upper = true;
                continue;
            }
            rv.push_back(upper && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
            upper = false;
        }
        return rv;
    }

    //! Adds each string as a mask
    DLLLOCAL void addStrings() {
        std::string str;
        for (size_t i = 0, e = text.size(); i < e && copied <= limit; ++i) {
            if (text[i] == '"' || text[i] == '\'') {
                if (!getString(i, str)) {
                    return;
                }
                addMask(str);
            }
        }
    }

    //! Finds the types of the google.protobuf.Any values; an object of another type can have the key "@type" too
    DLLLOCAL void findTypes() {
        // for each open object or array, if it is an object
        std::vector<bool> levels;
        std::vector<size_t> objects;
        bool key = false;
        bool type = false;
        std::string str;
        for (size_t i = 0, e = text.size(); i < e; ++i) {
            const char c = text[i];
            if (c == '"' || c == '\'') {
                const size_t pos = i;
                if (!getString(i, str)) {
                    return;
                }
                if (key) {
                    type = str == "@type";
                    key = false;
                } else if (type) {
                    auto r = any_types.emplace(objects.back(), pos);
                    if (!r.second) {
                        r.first->second = 0;
                    }
                    type = false;
                }
            } else if (c == '{' || c == '[') {
                key = c == '{';
                type = false;
                levels.push_back(key);
                if (key) {
                    objects.push_back(i);
                    if (objects.size() > MaxJsonObjects) {
                        return;
                    }
                }
            } else if (c == '}' || c == ']') {
                key = type = false;
                if (!levels.empty()) {
                    if (levels.back()) {
                        objects.pop_back();
                    }
                    levels.pop_back();
                }
            } else if (c == ',') {
                key = !levels.empty() && levels.back();
                type = false;
            } else if (isTokenChar(c)) {
                // a key without quotes, or a value that is no string
                key = type = false;
            }
        }
    }

    //! Adds the strings that are masks
    /** After some errors protobuf reads on and takes the fields of another message, so the types are known only as long
        as the text has none of them; an invalid text raises an exception in any case

        @return false if the text does not have the fields of the message
    */
    DLLLOCAL bool addMasks(const google::protobuf::Descriptor* root) {
        std::vector<Level> levels;
        size_t objects = 0;
        Expected next;
        next.desc = root;
        std::string str;
        for (size_t i = 0, e = text.size(); i < e && copied <= limit; ++i) {
            const char c = text[i];
            Level* level = levels.empty() ? nullptr : &levels.back();
            const bool key = level && level->object && level->key;
            if (c == '"' || c == '\'') {
                if (!getString(i, str)) {
                    return true;
                }
                if (key) {
                    if (!setKey(*level, str, next)) {
                        return false;
                    }
                    continue;
                }
                if (!setValue(level, next)) {
                    return false;
                }
                if (next.desc && isType(next.desc, "FieldMask")) {
                    addMask(str);
                }
            } else if (c == '{') {
                if (!setValue(level, next) || !addObject(levels, i, next)) {
                    return false;
                }
                if (++objects > MaxJsonObjects) {
                    return true;
                }
            } else if (c == '[') {
                if (!setValue(level, next) || !addArray(levels, i, next)) {
                    return false;
                }
                next = levels.back().all;
            } else if (c == '}' || c == ']') {
                if (level && level->arrays) {
                    --level->arrays;
                } else if (level) {
                    if (level->object) {
                        --objects;
                        oneofs.erase(oneofs.lower_bound({level->pos, nullptr}), oneofs.end());
                    }
                    levels.pop_back();
                }
            } else if (c == ',') {
                if (level) {
                    level->key = level->object;
                    next = level->all;
                }
            } else if (isTokenChar(c)) {
                const size_t start = i;
                while (i + 1 < e && isTokenChar(text[i + 1])) {
                    ++i;
                }
                if (key) {
                    if (!setKey(*level, text.substr(start, i + 1 - start), next)) {
                        return false;
                    }
                } else if ((next.null || text.compare(start, i + 1 - start, "null")) && !setValue(level, next)) {
                    return false;
                }
            }
        }
        return true;
    }

    DLLLOCAL static bool isTokenChar(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$'
            || c == '-' || c == '+' || c == '.';
    }

    DLLLOCAL static bool isType(const google::protobuf::Descriptor* desc, const char* name) {
        static constexpr char Prefix[] = "google.protobuf.";
        const auto& full_name = desc->full_name();
        return !full_name.compare(0, sizeof(Prefix) - 1, Prefix) && !full_name.compare(sizeof(Prefix) - 1,
            std::string::npos, name);
    }

    //! Handles a key of an object
    /** @param level the object
        @param key the key
        @param next the type of the value

        @return false if the object cannot have the key
    */
    DLLLOCAL bool setKey(Level& level, const std::string& key, Expected& next) {
        level.key = false;
        if (level.any && key == "@type") {
            next = Expected();
            return true;
        }
        if (!level.fields) {
            next = level.all;
            return true;
        }
        auto i = level.fields->find(key);
        if (i == level.fields->end()) {
            return false;
        }
        next = i->second;
        return true;
    }

    //! Returns google.protobuf.Value, which has the values in a Struct, ListValue or Value
    DLLLOCAL const google::protobuf::Descriptor* getValueType() const {
        // check() is called only if the schema has the type with the fields of protobuf's own definition: see
        // has_other_definition() for the types that the message type can contain, and get_hidden_type() for the types
        // that a google.protobuf.Any value can name
        const google::protobuf::Descriptor* rv = pool->FindMessageTypeByName("google.protobuf.Value");
        assert(rv);
        return rv;
    }

    //! Handles the start of a value; returns false if the oneof of the field has a member already
    DLLLOCAL bool setValue(const Level* level, const Expected& type) {
        return !level || !level->object || !type.oneof || oneofs.emplace(level->pos, type.oneof).second;
    }

    //! Adds a level for an array; returns false if the type cannot have one
    DLLLOCAL bool addArray(std::vector<Level>& levels, size_t pos, const Expected& type) {
        Level level{pos, 0, false, false, false, type, nullptr};
        const bool list = type.desc && (isType(type.desc, "Value") || isType(type.desc, "ListValue"));
        if (type.repeated) {
            // protobuf accepts arrays in the array, unless they are values
            level.all.repeated = !list;
        } else if (list && !type.map) {
            level.all.desc = getValueType();
        } else {
            return false;
        }
        if (!levels.empty() && !levels.back().object && levels.back().all.desc == level.all.desc
                && levels.back().all.repeated == level.all.repeated) {
            // a text can have millions of arrays in each other
            ++levels.back().arrays;
        } else {
            levels.push_back(level);
        }
        return true;
    }

    //! Adds a level for an object; returns false if the type cannot have one, or if it is not known
    DLLLOCAL bool addObject(std::vector<Level>& levels, size_t pos, const Expected& type) {
        const google::protobuf::Descriptor* desc = type.desc;
        Level level{pos, 0, true, true, false, Expected(), nullptr};
        if (type.map) {
            level.all.desc = desc;
            level.all.null = type.null;
        } else if (!desc) {
            return false;
        } else if (isType(desc, "Any")) {
            level.any = true;
            auto i = any_types.find(pos);
            if (i == any_types.end()) {
                // only an object without members is valid
                level.fields = &no_fields;
            } else {
                const google::protobuf::Descriptor* any_type = getAnyType(i->second);
                if (!any_type || isType(any_type, "ListValue")) {
                    // protobuf cannot convert a ListValue there
                    return false;
                }
                // the value of a type with a JSON format of its own is the member "value"
                level.fields = &getFields(any_type, is_json_type(any_type));
            }
        } else if (isType(desc, "Struct") || isType(desc, "Value")) {
            // the members can have any value, but none is a mask
            level.all.desc = getValueType();
        } else {
            level.fields = &getFields(desc);
        }
        levels.push_back(level);
        return true;
    }

    //! Returns the type that the string at a position names, or nullptr if there is none that can be read
    DLLLOCAL const google::protobuf::Descriptor* getAnyType(size_t pos) {
        static constexpr char Prefix[] = "type.googleapis.com/";
        std::string str;
        if (!pos || !getString(pos, str) || str.compare(0, sizeof(Prefix) - 1, Prefix)) {
            return nullptr;
        }
        const google::protobuf::Descriptor* rv = pool->FindMessageTypeByName(str.substr(sizeof(Prefix) - 1));
        return rv && isOrdinary(rv) ? rv : nullptr;
    }

    //! Returns the members of an object of a type; the reference stays valid
    /** @param desc the type
        @param any_value True for the google.protobuf.Any value of a type with a JSON format of its own
    */
    DLLLOCAL const fields_t& getFields(const google::protobuf::Descriptor* desc, bool any_value = false) {
        auto i = types.find({desc, any_value});
        if (i != types.end()) {
            return i->second;
        }
        fields_t& rv = types[{desc, any_value}];
        if (any_value) {
            rv["value"].desc = desc;
            return rv;
        }
        // protobuf looks for the JSON name first
        for (bool json_name : {true, false}) {
            for (int j = 0, e = desc->field_count(); j < e; ++j) {
                const google::protobuf::FieldDescriptor* field = desc->field(j);
                Expected type;
                type.desc = getType(field->message_type());
                type.map = field->is_map();
                type.repeated = field->is_repeated() && !type.map;
                type.oneof = field->containing_oneof();
                const google::protobuf::FieldDescriptor* value = field;
                if (type.map) {
                    value = type.desc->FindFieldByNumber(2);
                    type.desc = getType(value->message_type());
                }
                type.null = type.desc ? isType(type.desc, "Value")
                    : value->enum_type() && value->enum_type()->full_name() == "google.protobuf.NullValue";
                rv.emplace(json_name ? field->json_name() : field->name(), type);
            }
        }
        return rv;
    }

    //! Reads a hexadecimal number with four digits
    DLLLOCAL bool getHex(size_t pos, unsigned& code) const {
        if (pos + 4 > text.size()) {
            return false;
        }
        code = 0;
        for (size_t end = pos + 4; pos < end; ++pos) {
            const char c = text[pos];
            if (c >= '0' && c <= '9') {
                code = code * 16 + (c - '0');
            } else if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
                code = code * 16 + ((c | 0x20) - 'a' + 10);
            } else {
                return false;
            }
        }
        return true;
    }

    //! Reads a string
    /** @param i the position of the opening quote; set to the position of the closing quote
        @param str the string without escapes

        @return false if protobuf cannot read the string: the values before it are converted, but nothing after it
    */
    DLLLOCAL bool getString(size_t& i, std::string& str) const {
        str.clear();
        const char quote = text[i];
        const size_t e = text.size();
        for (++i; i < e; ++i) {
            char c = text[i];
            if (c == quote) {
                return true;
            }
            if (c != '\\') {
                str += c;
                continue;
            }
            if (++i == e) {
                return false;
            }
            c = text[i];
            if (c != 'u') {
                static constexpr char Escapes[] = "b\bf\fn\nr\rt\tv\v";
                for (const char* p = Escapes; *p; p += 2) {
                    if (c == *p) {
                        c = p[1];
                        break;
                    }
                }
                str += c;
                continue;
            }
            unsigned code;
            if (!getHex(i + 1, code)) {
                return false;
            }
            i += 4;
            if (code >= 0xd800 && code < 0xe000) {
                unsigned low;
                if (code >= 0xdc00 || text.compare(i + 1, 2, "\\u") || !getHex(i + 3, low) || low < 0xdc00
                    || low >= 0xe000) {
                    return false;
                }
                code = 0x10000 + ((code & 0x3ff) << 10) + (low & 0x3ff);
                i += 6;
            }
            if (code < 0x80) {
                str += static_cast<char>(code);
            } else if (code < 0x800) {
                str += static_cast<char>(0xc0 | (code >> 6));
                str += static_cast<char>(0x80 | (code & 0x3f));
            } else {
                if (code < 0x10000) {
                    str += static_cast<char>(0xe0 | (code >> 12));
                } else {
                    str += static_cast<char>(0xf0 | (code >> 18));
                    str += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
                }
                str += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
                str += static_cast<char>(0x80 | (code & 0x3f));
            }
        }
        return false;
    }

    //! Adds the bytes that protobuf copies for a mask, up to the first character that it does not accept
    DLLLOCAL void addMask(const std::string& mask) {
        groups.clear();
        size_t segment = 0;
        for (size_t i = 0, e = mask.size(); i < e && copied <= limit; ++i) {
            const char c = mask[i];
            if (c == '[') {
                // the key of a map, as in 'a["key"]', has no special characters
                const size_t start = i++;
                if (i >= e || mask[i] != '"') {
                    return;
                }
                for (++i; i < e && mask[i] != '"'; ++i) {
                    if (mask[i] == '\\') {
                        ++i;
                    }
                }
                if (++i >= e || mask[i] != ']') {
                    return;
                }
                segment += i + 1 - start;
                continue;
            }
            if (c != '(' && c != ')' && c != ',') {
                ++segment;
                continue;
            }
            // the path of the group, a dot, and the segment
            const size_t path = (groups.empty() ? 0 : groups.back() + 1) + segment;
            copied += path;
            segment = 0;
            if (c == '(') {
                groups.push_back(path);
            } else if (c == ')') {
                if (groups.empty()) {
                    return;
                }
                groups.pop_back();
            }
        }
    }
};
#endif

QoreHashNode* QoreProtobufSchema::fromJson(const char* type, const QoreString& json,
        ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    const PrototypeInfo* info;
    const google::protobuf::Message* proto = getPrototype(desc, xsink, &info);
    if (!proto || checkJson(desc, *info, true, xsink)) {
        return nullptr;
    }

    std::unique_ptr<google::protobuf::Message> msg(proto->New());

    google::protobuf::util::JsonParseOptions opts;
    opts.ignore_unknown_fields = false;

    // libprotobuf parses JSON as UTF-8 text: the text is checked in its own encoding and converted to UTF-8
    if (q_check_text_encoding(json.getEncoding(), json.c_str(), json.size(), "ProtobufSchema::fromJson()",
            "JSON text", xsink)) {
        return nullptr;
    }
    TempEncodingHelper utf8_json(json, QCS_UTF8, xsink);
    if (!utf8_json) {
        return nullptr;
    }

    const std::string text(utf8_json->c_str(), utf8_json->size());
    // protobuf refuses more levels too, but only after much time: it needs the third power of their number for some
    // types
    if (has_too_many_json_levels(text)) {
        xsink->raiseException("PROTOBUF-JSON-ERROR", "failed to parse JSON as message type '%s': arrays and objects "
            "are nested more than %u levels deep", type, MaxJsonLevels);
        return nullptr;
    }
#ifndef QORE_PROTOBUF_V22_PLUS
    if (info->any && FieldMaskCheck(text).checkTypeNames(xsink)) {
        return nullptr;
    }
    if ((info->field_mask || info->any) && FieldMaskCheck(text).check(desc, xsink)) {
        return nullptr;
    }
#endif
    decltype(google::protobuf::util::JsonStringToMessage(text, msg.get(), opts)) status;
    if (call_protobuf([&] { status = google::protobuf::util::JsonStringToMessage(text, msg.get(), opts); }, xsink)) {
        return nullptr;
    }
    if (!status.ok()) {
        xsink->raiseException("PROTOBUF-JSON-ERROR", "failed to parse JSON as message type '%s': %s",
            type, status.ToString().c_str());
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(ProtobufHelper::messageToHash(*msg, "ProtobufSchema::fromJson()", xsink), xsink);
    // a small message is converted without a check
    if (*xsink || qore_check_cancel(xsink, "converting JSON to a protobuf message")) {
        return nullptr;
    }
    return rv.release();
}

google::protobuf::Message* CustomOptions::getMessage(google::protobuf::FileDescriptorProto& file, int32_t node) const {
    if (node < 0) {
        return &file;
    }
    const Node& n = nodes[node];
    google::protobuf::Message* msg = getMessage(file, n.outer);
    const google::protobuf::Reflection* refl = msg->GetReflection();
    const google::protobuf::FieldDescriptor* field = msg->GetDescriptor()->FindFieldByNumber(n.field);
    assert(field && field->is_repeated() && refl->FieldSize(*msg, field) > n.index);
    return refl->MutableRepeatedMessage(msg, field, n.index);
}

void CustomOptions::restore(google::protobuf::FileDescriptorProto& file) const {
    for (const Element& element : elements) {
        google::protobuf::Message* msg = getMessage(file, element.node);
        msg = msg->GetReflection()->MutableMessage(msg, msg->GetDescriptor()->FindFieldByName("options"));
        std::unique_ptr<google::protobuf::Message> options(msg->New());
        // the data was written here, so it can be read
        [[maybe_unused]] const bool ok = options->ParsePartialFromString(values[element.value]);
        assert(ok);
        msg->MergeFrom(*options);
    }
}

BinaryNode* QoreProtobufSchema::serializeFile(const google::protobuf::FileDescriptor* fd, ExceptionSink* xsink) const {
    google::protobuf::FileDescriptorProto fdp;
    fd->CopyTo(&fdp);
    // the custom options that protobuf did not get
    auto i = fd->pool() == getPool() ? custom_options.find(std::string(fd->name())) : custom_options.end();
    if (i != custom_options.end()) {
        i->second.restore(fdp);
    }
    // a value without a required field could not be read again
    if (!fdp.IsInitialized()) {
        std::string missing;
        if (find_first_missing_required(fdp, missing)) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                "failed to serialize FileDescriptorProto for '%s': a required field is not set ('%s')",
                std::string(fd->name()).c_str(), missing.c_str());
        } else {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                "failed to serialize FileDescriptorProto for '%s': a required field is not set",
                std::string(fd->name()).c_str());
        }
        return nullptr;
    }
    std::string data;
    bool ok = false;
    if (call_protobuf([&] { ok = fdp.SerializePartialToString(&data); }, xsink,
            "PROTOBUF-SCHEMA-ERROR", "serialize a file descriptor")) {
        return nullptr;
    }
    if (!ok) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "failed to serialize FileDescriptorProto for '%s'",
            std::string(fd->name()).c_str());
        return nullptr;
    }
    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
    bin->append(data.data(), data.size());
    return bin.release();
}

QoreListNode* QoreProtobufSchema::serializeFileDescriptors(ExceptionSink* xsink) const {
    assert(file_desc);
    // protobuf calls itself for each level of the types in a file
    if (check_message_stack(xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> list(new QoreListNode(binaryTypeInfo), xsink);

    // Collect all file descriptors
    std::set<const google::protobuf::FileDescriptor*> all_fds;
    if (!file_descs.empty()) {
        for (auto* fd : file_descs) {
            all_fds.insert(fd);
        }
    } else {
        all_fds.insert(file_desc);
    }

    // Add transitive dependencies
    std::vector<const google::protobuf::FileDescriptor*> work(all_fds.begin(), all_fds.end());
    for (size_t i = 0; i < work.size(); ++i) {
        for (int j = 0; j < work[i]->dependency_count(); ++j) {
            auto* dep = work[i]->dependency(j);
            if (all_fds.insert(dep).second) {
                work.push_back(dep);
            }
        }
    }

    // Serialize each descriptor
    for (auto* fd : all_fds) {
        if (qore_check_cancel(xsink, "serializing protobuf descriptors")) {
            return nullptr;
        }
        BinaryNode* bin = serializeFile(fd, xsink);
        if (!bin) {
            return nullptr;
        }
        list->push(bin, xsink);
    }

    return list.release();
}

QoreListNode* QoreProtobufSchema::serializeFileWithDeps(
        const google::protobuf::FileDescriptor* fd, ExceptionSink* xsink) const {
    // protobuf calls itself for each level of the types in a file
    if (check_message_stack(xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> list(new QoreListNode(binaryTypeInfo), xsink);

    // Collect the file and its transitive dependencies via BFS
    std::set<const google::protobuf::FileDescriptor*> seen;
    std::vector<const google::protobuf::FileDescriptor*> work;
    seen.insert(fd);
    work.push_back(fd);

    for (size_t i = 0; i < work.size(); ++i) {
        for (int j = 0; j < work[i]->dependency_count(); ++j) {
            auto* dep = work[i]->dependency(j);
            if (seen.insert(dep).second) {
                work.push_back(dep);
            }
        }
    }

    // Serialize in reverse BFS order so dependencies appear before dependents;
    // this allows receivers to build descriptors in list order
    for (auto it = work.rbegin(); it != work.rend(); ++it) {
        if (qore_check_cancel(xsink, "serializing protobuf descriptors")) {
            return nullptr;
        }
        BinaryNode* bin = serializeFile(*it, xsink);
        if (!bin) {
            return nullptr;
        }
        list->push(bin, xsink);
    }

    return list.release();
}

QoreListNode* QoreProtobufSchema::serializeFileDescriptorForSymbol(const char* symbol,
        ExceptionSink* xsink) const {
    const google::protobuf::DescriptorPool* pool = getPool();

    // FindFileContainingSymbol handles services, messages, enums, methods, etc.
    const google::protobuf::FileDescriptor* fd = ProtobufHelper::isNoSymbol(symbol) ? nullptr
        : pool->FindFileContainingSymbol(symbol);
    if (!fd) {
        xsink->raiseException("PROTOBUF-SYMBOL-NOT-FOUND",
            "symbol '%s' not found in schema", symbol);
        return nullptr;
    }

    return serializeFileWithDeps(fd, xsink);
}

QoreListNode* QoreProtobufSchema::serializeFileDescriptorByName(const char* filename,
        ExceptionSink* xsink) const {
    const google::protobuf::DescriptorPool* pool = getPool();
    const google::protobuf::FileDescriptor* fd = pool->FindFileByName(filename);
    if (!fd) {
        xsink->raiseException("PROTOBUF-FILE-NOT-FOUND",
            "file '%s' not found in schema", filename);
        return nullptr;
    }

    return serializeFileWithDeps(fd, xsink);
}

const char* QoreProtobufSchema::fieldTypeName(google::protobuf::FieldDescriptor::Type type) {
    using FD = google::protobuf::FieldDescriptor;
    switch (type) {
        case FD::TYPE_DOUBLE:   return "double";
        case FD::TYPE_FLOAT:    return "float";
        case FD::TYPE_INT64:    return "int64";
        case FD::TYPE_UINT64:   return "uint64";
        case FD::TYPE_INT32:    return "int32";
        case FD::TYPE_FIXED64:  return "fixed64";
        case FD::TYPE_FIXED32:  return "fixed32";
        case FD::TYPE_BOOL:     return "bool";
        case FD::TYPE_STRING:   return "string";
        case FD::TYPE_GROUP:    return "group";
        case FD::TYPE_MESSAGE:  return "message";
        case FD::TYPE_BYTES:    return "bytes";
        case FD::TYPE_UINT32:   return "uint32";
        case FD::TYPE_ENUM:     return "enum";
        case FD::TYPE_SFIXED32: return "sfixed32";
        case FD::TYPE_SFIXED64: return "sfixed64";
        case FD::TYPE_SINT32:   return "sint32";
        case FD::TYPE_SINT64:   return "sint64";
        default:                return "unknown";
    }
}

#ifndef QORE_PROTOBUF_V22_PLUS
const char* QoreProtobufSchema::fieldLabelName(google::protobuf::FieldDescriptor::Label label) {
    using FD = google::protobuf::FieldDescriptor;
    switch (label) {
        case FD::LABEL_OPTIONAL: return "optional";
        case FD::LABEL_REQUIRED: return "required";
        case FD::LABEL_REPEATED: return "repeated";
        default:                 return "unknown";
    }
}
#endif

QoreHashNode* QoreProtobufSchema::getEnumHash(const google::protobuf::EnumDescriptor* edesc, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    for (int i = 0; i < edesc->value_count(); ++i) {
        const google::protobuf::EnumValueDescriptor* ev = edesc->value(i);
        result->setKeyValue(std::string(ev->name()), (int64)ev->number(), xsink);
    }
    return result.release();
}

QoreHashNode* QoreProtobufSchema::buildFieldInfo(const google::protobuf::FieldDescriptor* field,
        enum_map_t& enums, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);

    if (field->is_map()) {
        info->setKeyValue("type", new QoreStringNode("map"), xsink);
        info->setKeyValue("number", (int64)field->number(), xsink);

        // Map key type
        const google::protobuf::FieldDescriptor* key_field = field->message_type()->map_key();
        info->setKeyValue("key_type", new QoreStringNode(fieldTypeName(key_field->type())), xsink);

        // Map value type
        const google::protobuf::FieldDescriptor* value_field = field->message_type()->map_value();
        info->setKeyValue("value_type", new QoreStringNode(fieldTypeName(value_field->type())), xsink);

        if (value_field->type() == google::protobuf::FieldDescriptor::TYPE_MESSAGE) {
            info->setKeyValue("value_message_type",
                new QoreStringNode(std::string(value_field->message_type()->full_name())), xsink);
        }
        if (value_field->type() == google::protobuf::FieldDescriptor::TYPE_ENUM) {
            info->setKeyValue("value_enum_type",
                new QoreStringNode(std::string(value_field->enum_type()->full_name())), xsink);
        }
    } else {
        info->setKeyValue("type", new QoreStringNode(fieldTypeName(field->type())), xsink);
        info->setKeyValue("number", (int64)field->number(), xsink);
#ifdef QORE_PROTOBUF_V22_PLUS
        const char* label_str = field->is_repeated() ? "repeated"
            : field->is_required() ? "required" : "optional";
        info->setKeyValue("label", new QoreStringNode(label_str), xsink);
#else
        info->setKeyValue("label", new QoreStringNode(fieldLabelName(field->label())), xsink);
#endif

        if (field->type() == google::protobuf::FieldDescriptor::TYPE_MESSAGE) {
            info->setKeyValue("message_type",
                new QoreStringNode(std::string(field->message_type()->full_name())), xsink);
        }

        if (field->type() == google::protobuf::FieldDescriptor::TYPE_ENUM) {
            info->setKeyValue("enum_type",
                new QoreStringNode(std::string(field->enum_type()->full_name())), xsink);

            // Include enum values inline; all fields with the enum share one hash
            const google::protobuf::EnumDescriptor* edesc = field->enum_type();
            auto i = enums.find(edesc);
            if (i == enums.end()) {
                ReferenceHolder<QoreHashNode> enum_vals(getEnumHash(edesc, xsink), xsink);
                enums.emplace(edesc, *enum_vals);
                info->setKeyValue("enum_values", enum_vals.release(), xsink);
            } else {
                info->setKeyValue("enum_values", i->second->hashRefSelf(), xsink);
            }
        }

        // oneof info
        if (field->containing_oneof()) {
            info->setKeyValue("oneof",
                new QoreStringNode(std::string(field->containing_oneof()->name())), xsink);
        }
    }

    return info.release();
}

QoreHashNode* QoreProtobufSchema::getMessageSchema(const char* type, ExceptionSink* xsink) const {
    const google::protobuf::Descriptor* desc = findMessageDescriptor(type, xsink);
    if (!desc) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    result->setKeyValue("name", new QoreStringNode(std::string(desc->full_name())), xsink);

    // the hashes are referenced by the information of the fields
    enum_map_t enums;
    ReferenceHolder<QoreHashNode> fields(new QoreHashNode(autoTypeInfo), xsink);
    for (int i = 0; i < desc->field_count(); ++i) {
        const google::protobuf::FieldDescriptor* field = desc->field(i);
        QoreHashNode* field_info = buildFieldInfo(field, enums, xsink);
        if (*xsink) {
            return nullptr;
        }
        fields->setKeyValue(std::string(field->name()), field_info, xsink);
    }

    result->setKeyValue("fields", fields.release(), xsink);
    return result.release();
}

QoreHashNode* QoreProtobufSchema::getEnumValues(const char* enum_type, ExceptionSink* xsink) const {
    assert(file_desc);
    const google::protobuf::DescriptorPool* pool = getPool();
    const bool possible = !ProtobufHelper::isNoSymbol(enum_type);
    const google::protobuf::EnumDescriptor* edesc = possible ? pool->FindEnumTypeByName(enum_type) : nullptr;
    if (!edesc && possible) {
        // Try prepending the package name
        std::string pkg(file_desc->package());
        if (!pkg.empty()) {
            edesc = pool->FindEnumTypeByName(pkg + "." + enum_type);
        }
    }
    if (!edesc) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR", "enum type '%s' not found in schema", enum_type);
        return nullptr;
    }

    return getEnumHash(edesc, xsink);
}

// Programmatic schema definition constructor
QoreProtobufSchema::QoreProtobufSchema(const QoreHashNode* schema_def, ExceptionSink* xsink) {
    // the code of another protobuf library version must not run on this module's objects (qore#8402)
    if (protobuf_check_library_conflict(xsink)) {
        return;
    }
    buildFromHash(schema_def, xsink);
}

// Scalar type names recognized by the programmatic constructor
static const QoreNeverDestroyed<std::map<std::string, google::protobuf::FieldDescriptorProto::Type>> scalar_type_map_storage(
    std::initializer_list<std::pair<const std::string, google::protobuf::FieldDescriptorProto::Type>>{
    {"double",   google::protobuf::FieldDescriptorProto::TYPE_DOUBLE},
    {"float",    google::protobuf::FieldDescriptorProto::TYPE_FLOAT},
    {"int64",    google::protobuf::FieldDescriptorProto::TYPE_INT64},
    {"uint64",   google::protobuf::FieldDescriptorProto::TYPE_UINT64},
    {"int32",    google::protobuf::FieldDescriptorProto::TYPE_INT32},
    {"fixed64",  google::protobuf::FieldDescriptorProto::TYPE_FIXED64},
    {"fixed32",  google::protobuf::FieldDescriptorProto::TYPE_FIXED32},
    {"bool",     google::protobuf::FieldDescriptorProto::TYPE_BOOL},
    {"string",   google::protobuf::FieldDescriptorProto::TYPE_STRING},
    {"bytes",    google::protobuf::FieldDescriptorProto::TYPE_BYTES},
    {"uint32",   google::protobuf::FieldDescriptorProto::TYPE_UINT32},
    {"sfixed32", google::protobuf::FieldDescriptorProto::TYPE_SFIXED32},
    {"sfixed64", google::protobuf::FieldDescriptorProto::TYPE_SFIXED64},
    {"sint32",   google::protobuf::FieldDescriptorProto::TYPE_SINT32},
    {"sint64",   google::protobuf::FieldDescriptorProto::TYPE_SINT64},
});
static const std::map<std::string, google::protobuf::FieldDescriptorProto::Type>& scalar_type_map =
    scalar_type_map_storage.value;

//! Resolve a field type string to a FieldDescriptorProto::Type
/** @param type_str the type name string
    @param is_reference set to true if the type is a message/enum reference (not a scalar)
    @return the protobuf field type
*/
static google::protobuf::FieldDescriptorProto::Type resolveFieldType(const char* type_str,
        bool& is_reference) {
    auto it = scalar_type_map.find(type_str);
    if (it != scalar_type_map.end()) {
        is_reference = false;
        return it->second;
    }
    // Not a scalar type — treat as a message or enum type reference
    is_reference = true;
    return google::protobuf::FieldDescriptorProto::TYPE_MESSAGE;
}

static google::protobuf::FieldDescriptorProto::Label resolveFieldLabel(const char* label_str) {
    using FDP = google::protobuf::FieldDescriptorProto;
    if (!strcmp(label_str, "repeated")) return FDP::LABEL_REPEATED;
    if (!strcmp(label_str, "required")) return FDP::LABEL_REQUIRED;
    return FDP::LABEL_OPTIONAL;
}

//! The maximum nesting depth of the messages of a schema definition
/** the recursion limit of protobuf for nested messages (version 3.21 accepts 31 levels), which protobuf checks only
    after the whole definition has been converted; without a limit here, a deeply nested definition exhausts the stack
*/
static constexpr unsigned MaxDefinitionDepth = 32;

//! The maximum number of elements in a schema definition
/** Hashes and lists are shared, so a small definition can use each of its parts many times, and protobuf makes a copy
    of a part for each use (qore#9717)
*/
static constexpr size_t MaxDefinitionElements = 100000;

//! Counts the elements of a schema definition: messages, fields, oneofs, enums, enum values, services and methods
class DefinitionSize {
public:
    //! the size of the package name, which starts each full name
    size_t package = 0;

    //! Counts an element
    /** @param scope the size of the names of the elements around it and of its own name: protobuf stores the full name
        of each element
        @param xsink a Qore-language exception is raised here if there are too many elements or if the thread is
        cancelled

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int addElement(size_t scope, ExceptionSink* xsink) {
        return add(1, xsink) || addText(scope, xsink) ? -1 : 0;
    }

    //! Counts the text of a name or type, which is copied also: every 1000 bytes are an element
    DLLLOCAL int addText(size_t size, ExceptionSink* xsink) {
        text += size;
        size_t n = text / 1000;
        text %= 1000;
        return n ? add(n, xsink) : 0;
    }

private:
    DLLLOCAL int add(size_t n, ExceptionSink* xsink) {
        elements += n;
        if (elements > MaxDefinitionElements) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "the schema definition has more than %zu elements",
                MaxDefinitionElements);
            return -1;
        }
        if (++calls % 256) {
            return 0;
        }
        return qore_check_cancel(xsink, "building a protobuf schema") ? -1 : 0;
    }

    size_t elements = 0;
    size_t text = 0;
    unsigned calls = 0;
};

//! The location of a value in a schema definition
/** Each location refers to the location around it, and the text is made only for an exception: a text for each level
    would need memory in proportion to the square of the nesting depth.  The locations and keys that a location refers
    to must exist as long as it is used.
*/
class DefinitionPath {
public:
    //! a key of the schema definition
    DLLLOCAL DefinitionPath(DefinitionSize& size, const char* key) : size(size), scope(size.package), key(key) {
    }

    //! a key of the hash at a location
    DLLLOCAL DefinitionPath(const DefinitionPath& parent, const char* key)
            : size(parent.size), scope(parent.scope + strlen(key)), parent(&parent), key(key) {
    }

    //! an element of the list at a location
    DLLLOCAL DefinitionPath(const DefinitionPath& parent, size_t index)
            : size(parent.size), scope(parent.scope), parent(&parent), index(index) {
    }

    //! Returns the text of the location (ex: "messages.Person.fields[0]")
    DLLLOCAL std::string toString() const {
        std::vector<const DefinitionPath*> steps;
        for (const DefinitionPath* p = this; p; p = p->parent) {
            steps.push_back(p);
        }
        std::string rv;
        for (auto i = steps.rbegin(), e = steps.rend(); i != e; ++i) {
            const DefinitionPath& step = **i;
            if (!step.key) {
                rv += "[" + std::to_string(step.index) + "]";
                continue;
            }
            if (step.parent) {
                rv += ".";
            }
            rv += step.key;
        }
        return rv;
    }

    //! Counts the element at the location (see DefinitionSize::addElement())
    DLLLOCAL int addElement(ExceptionSink* xsink) const {
        return size.addElement(scope, xsink);
    }

    //! the size of the whole schema definition
    DefinitionSize& size;

    //! the size of the package name and of the keys in the location, about the size of the full name (without the dots)
    size_t scope;

private:
    const DefinitionPath* parent = nullptr;
    //! the key, or nullptr for a list element
    const char* key = nullptr;
    size_t index = 0;
};

//! Checks a string that is copied from a schema definition with check_definition_string() and counts its size
static int take_definition_string(const QoreString& str, const char* what, const char* what_plural,
        DefinitionSize& size, ExceptionSink* xsink) {
    return size.addText(str.size(), xsink) || check_definition_string(str, what, what_plural, xsink) ? -1 : 0;
}

//! Counts the element at a location and returns the hash in its value, or nullptr if there is none
/** QoreValue::get() does not check the type of the value, so the type must be checked first (qore#9697)

    @param val the value
    @param path the location of the value in the definition
    @param xsink a Qore-language exception is raised here if the value has another type
*/
static const QoreHashNode* get_definition_hash(const QoreValue& val, const DefinitionPath& path, ExceptionSink* xsink) {
    if (path.addElement(xsink)) {
        return nullptr;
    }
    if (val.isNullOrNothing()) {
        return nullptr;
    }
    if (val.getType() != NT_HASH) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be a hash; got type '%s' instead",
            path.toString().c_str(), val.getFullTypeName());
        return nullptr;
    }
    return val.get<const QoreHashNode>();
}

//! Returns the list in a value of a schema definition, or nullptr if there is no value or the value is not a list
/** @param val the value
    @param path the location of the value in the definition
    @param xsink a Qore-language exception is raised here if the value has another type
*/
static const QoreListNode* get_definition_list(const QoreValue& val, const DefinitionPath& path, ExceptionSink* xsink) {
    if (val.isNullOrNothing()) {
        return nullptr;
    }
    if (val.getType() != NT_LIST) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be a list; got type '%s' instead",
            path.toString().c_str(), val.getFullTypeName());
        return nullptr;
    }
    return val.get<const QoreListNode>();
}

//! Returns the 32-bit integer in a value of a schema definition, or raises an exception if it has another type or is
//! out of range
/** @param val the value
    @param path the location of the value in the definition
    @param out receives the 32-bit integer on success
    @param xsink a Qore-language exception is raised here if the value is not an integer or does not fit in 32 bits

    @return 0 for OK, -1 if an exception was raised
*/
static int get_definition_int32(const QoreValue& val, const DefinitionPath& path, int32_t& out,
        ExceptionSink* xsink) {
    if (val.getType() != NT_INT) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be an integer; got type '%s' instead",
            path.toString().c_str(), val.getFullTypeName());
        return -1;
    }
    int64 v = val.getAsBigInt();
    if (v < INT32_MIN || v > INT32_MAX) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be a 32-bit integer; got " QLLD " instead",
            path.toString().c_str(), v);
        return -1;
    }
    out = static_cast<int32_t>(v);
    return 0;
}

//! Raises an exception if an element of a schema definition has options that a definition cannot have
/** @param def the element
    @param path the location of the element in the definition
    @param xsink a Qore-language exception is raised here if there is such an option
    @param allowed the name of the option that the element can have, or nullptr

    @return 0 for OK, -1 if an exception was raised
*/
static int check_definition_options(const QoreHashNode* def, const DefinitionPath& path, ExceptionSink* xsink,
        const char* allowed = nullptr) {
    const QoreValue val = def->getKeyValue("options");
    if (val.isNullOrNothing()) {
        return 0;
    }
    if (val.getType() != NT_HASH) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be a hash; got type '%s' instead",
            DefinitionPath(path, "options").toString().c_str(), val.getFullTypeName());
        return -1;
    }
    ConstHashIterator hi(val.get<const QoreHashNode>());
    while (hi.next()) {
        if (!hi.get().isNullOrNothing() && (!allowed || strcmp(hi.getKey(), allowed))) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' has the option '%s', which a schema definition cannot "
                "have; use the text of a schema or serialized descriptors instead", path.toString().c_str(),
                hi.getKey());
            return -1;
        }
    }
    return 0;
}

//! Adds the enums of a schema definition to a message or a file
/** @param enums_val the value of the "enums" key
    @param path the location of the value in the definition
    @param add_enum adds an enum to the message or the file and returns it
    @param xsink a Qore-language exception is raised here if a value has the wrong type
*/
template <typename F>
static void build_enums(const QoreValue& enums_val, const DefinitionPath& path, F add_enum, ExceptionSink* xsink) {
    const QoreHashNode* enums = get_definition_hash(enums_val, path, xsink);
    if (!enums) {
        return;
    }
    ConstHashIterator ehi(enums);
    while (ehi.next()) {
        google::protobuf::EnumDescriptorProto* edp = add_enum();
        edp->set_name(ehi.getKey());

        const DefinitionPath enum_path(path, ehi.getKey());
        const QoreHashNode* enum_def = get_definition_hash(ehi.get(), enum_path, xsink);
        if (*xsink) {
            return;
        }
        if (!enum_def) {
            continue;
        }
        if (check_definition_options(enum_def, enum_path, xsink)) {
            return;
        }
        const DefinitionPath values_path(enum_path, "values");
        const QoreHashNode* values = get_definition_hash(enum_def->getKeyValue("values"), values_path, xsink);
        if (*xsink) {
            return;
        }
        if (!values) {
            continue;
        }
        ConstHashIterator vhi(values);
        while (vhi.next()) {
            if (path.size.addElement(path.scope + strlen(vhi.getKey()), xsink)) {
                return;
            }
            int32_t num;
            if (get_definition_int32(vhi.get(), DefinitionPath(values_path, vhi.getKey()), num, xsink)) {
                return;
            }
            google::protobuf::EnumValueDescriptorProto* evdp = edp->add_value();
            evdp->set_name(vhi.getKey());
            evdp->set_number(num);
        }
    }
}

void QoreProtobufSchema::buildMessage(google::protobuf::DescriptorProto* msg,
        const QoreHashNode* msg_def, const DefinitionPath& path, unsigned depth, ExceptionSink* xsink) {
    if (depth > MaxDefinitionDepth) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "message '%s' is nested more than %u levels deep",
            path.toString().c_str(), MaxDefinitionDepth);
        return;
    }
    if (q_check_stack(xsink)) {
        return;
    }

    if (check_definition_options(msg_def, path, xsink)) {
        return;
    }

    // Process fields
    QoreValue fields_val = msg_def->getKeyValue("fields");
    if (!fields_val.isNullOrNothing()) {
        const DefinitionPath fields_path(path, "fields");
        const QoreListNode* fields = get_definition_list(fields_val, fields_path, xsink);
        if (!fields) {
            return;
        }
        for (size_t i = 0; i < fields->size(); ++i) {
            QoreValue fval = fields->retrieveEntry(i);
            const DefinitionPath field_path(fields_path, i);
            const QoreHashNode* field_def = get_definition_hash(fval, field_path, xsink);
            if (*xsink) {
                return;
            }
            if (!field_def) {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "field definition at index %d must be a hash", (int)i);
                return;
            }

            google::protobuf::FieldDescriptorProto* fdp = msg->add_field();

            // name (required)
            QoreValue name_val = field_def->getKeyValue("name");
            if (name_val.isNullOrNothing()) {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "field definition at index %d missing required 'name'", (int)i);
                return;
            }
            QoreStringValueHelper name_str(name_val);
            if (take_definition_string(**name_str, "field name", "field names", path.size, xsink)) {
                return;
            }
            fdp->set_name(name_str->c_str());

            // number (required)
            QoreValue number_val = field_def->getKeyValue("number");
            if (number_val.isNullOrNothing()) {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "field '%s' missing required 'number'", name_str->c_str());
                return;
            }
            int32_t field_number;
            if (get_definition_int32(number_val, DefinitionPath(field_path, "number"), field_number, xsink)) {
                return;
            }
            fdp->set_number(field_number);

            // type (required)
            QoreValue type_val = field_def->getKeyValue("type");
            if (type_val.isNullOrNothing()) {
                xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                    "field '%s' missing required 'type'", name_str->c_str());
                return;
            }
            QoreStringValueHelper type_str(type_val);
            if (take_definition_string(**type_str, "field type", "field types", path.size, xsink)) {
                return;
            }
            bool is_reference = false;
            auto ftype = resolveFieldType(type_str->c_str(), is_reference);
            if (is_reference) {
                // Message or enum reference — leave type unset so DescriptorPool resolves it across all scopes
                fdp->set_type_name(type_str->c_str());
            } else {
                fdp->set_type(ftype);
            }

            // label (optional, defaults to "optional")
            QoreValue label_val = field_def->getKeyValue("label");
            if (!label_val.isNullOrNothing()) {
                QoreStringValueHelper label_str(label_val);
                if (take_definition_string(**label_str, "field label", "field labels", path.size, xsink)) {
                    return;
                }
                fdp->set_label(resolveFieldLabel(label_str->c_str()));
            } else {
                fdp->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
            }

            // Check for map field: "map_key_type" and "map_value_type" present
            QoreValue map_key_val = field_def->getKeyValue("map_key_type");
            QoreValue map_val_val = field_def->getKeyValue("map_value_type");
            if (!map_key_val.isNullOrNothing() && !map_val_val.isNullOrNothing()) {
                // Map fields are implemented as repeated fields of a synthetic MapEntry message
                QoreStringValueHelper map_key_str(map_key_val);
                QoreStringValueHelper map_val_str(map_val_val);
                if (take_definition_string(**map_key_str, "map key type", "map key types", path.size, xsink)
                        || take_definition_string(**map_val_str, "map value type", "map value types", path.size,
                            xsink)) {
                    return;
                }

                // Key field (always field number 1): protobuf only allows integral, bool, or string map keys
                bool key_is_ref = false;
                auto key_type = resolveFieldType(map_key_str->c_str(), key_is_ref);
                if (key_is_ref
                        || key_type == google::protobuf::FieldDescriptorProto::TYPE_FLOAT
                        || key_type == google::protobuf::FieldDescriptorProto::TYPE_DOUBLE
                        || key_type == google::protobuf::FieldDescriptorProto::TYPE_BYTES) {
                    xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
                        "'%s' cannot be '%s': key in map fields must be an integral, bool, or string type",
                        DefinitionPath(field_path, "map_key_type").toString().c_str(), map_key_str->c_str());
                    return;
                }

                // Build the synthetic MapEntry nested message
                std::string entry_name = std::string(name_str->c_str()) + "Entry";
                google::protobuf::DescriptorProto* entry = msg->add_nested_type();
                entry->set_name(entry_name);

                // Key field (always field number 1)
                google::protobuf::FieldDescriptorProto* key_fdp = entry->add_field();
                key_fdp->set_name("key");
                key_fdp->set_number(1);
                key_fdp->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
                key_fdp->set_type(key_type);

                // Value field (always field number 2)
                google::protobuf::FieldDescriptorProto* val_fdp = entry->add_field();
                val_fdp->set_name("value");
                val_fdp->set_number(2);
                val_fdp->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
                bool val_is_ref = false;
                auto val_type = resolveFieldType(map_val_str->c_str(), val_is_ref);
                if (val_is_ref) {
                    val_fdp->set_type_name(map_val_str->c_str());
                } else {
                    val_fdp->set_type(val_type);
                }

                // The map field itself is a repeated field of the entry type
                fdp->set_type(google::protobuf::FieldDescriptorProto::TYPE_MESSAGE);
                fdp->set_type_name(entry_name);
                fdp->set_label(google::protobuf::FieldDescriptorProto::LABEL_REPEATED);
            }

            // oneof_index (optional — set by oneof processing below)
            QoreValue oneof_idx_val = field_def->getKeyValue("oneof_index");
            if (!oneof_idx_val.isNullOrNothing()) {
                int32_t oneof_idx;
                if (get_definition_int32(oneof_idx_val, DefinitionPath(field_path, "oneof_index"), oneof_idx, xsink)) {
                    return;
                }
                fdp->set_oneof_index(oneof_idx);
            }

            // options (optional)
            QoreValue opts_val = field_def->getKeyValue("options");
            if (!opts_val.isNullOrNothing()) {
                const QoreHashNode* opts = get_definition_hash(opts_val, DefinitionPath(field_path, "options"), xsink);
                if (!opts || check_definition_options(field_def, field_path, xsink, "packed")) {
                    return;
                }
                QoreValue packed_val = opts->getKeyValue("packed");
                if (!packed_val.isNullOrNothing()) {
                    if (packed_val.getType() != NT_BOOLEAN && packed_val.getType() != NT_INT) {
                        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'%s' must be a bool or an int; got type "
                            "'%s' instead",
                            DefinitionPath(DefinitionPath(field_path, "options"), "packed").toString().c_str(),
                            packed_val.getFullTypeName());
                        return;
                    }
                    // false has an effect also: proto3 packs repeated fields of numbers by default
                    fdp->mutable_options()->set_packed(packed_val.getAsBool());
                }
            }
        }
    }

    // Process oneofs
    QoreValue oneofs_val = msg_def->getKeyValue("oneofs");
    if (!oneofs_val.isNullOrNothing()) {
        const DefinitionPath oneofs_path(path, "oneofs");
        const QoreHashNode* oneofs = get_definition_hash(oneofs_val, oneofs_path, xsink);
        if (!oneofs) {
            return;
        }
        ConstHashIterator ohi(oneofs);
        while (ohi.next()) {
            google::protobuf::OneofDescriptorProto* odp = msg->add_oneof_decl();
            odp->set_name(ohi.getKey());

            // Process oneof member fields
            const DefinitionPath oneof_path(oneofs_path, ohi.getKey());
            const QoreHashNode* oneof_def = get_definition_hash(ohi.get(), oneof_path, xsink);
            if (*xsink) {
                return;
            }
            if (!oneof_def) {
                continue;
            }
            if (check_definition_options(oneof_def, oneof_path, xsink)) {
                return;
            }
            QoreValue oneof_fields_val = oneof_def->getKeyValue("fields");
            if (oneof_fields_val.isNullOrNothing()) {
                continue;
            }
            const DefinitionPath oneof_fields_path(oneof_path, "fields");
            const QoreListNode* oneof_fields = get_definition_list(oneof_fields_val, oneof_fields_path, xsink);
            if (!oneof_fields) {
                return;
            }

            int oneof_index = msg->oneof_decl_size() - 1;
            for (size_t j = 0; j < oneof_fields->size(); ++j) {
                QoreValue ofval = oneof_fields->retrieveEntry(j);
                const DefinitionPath ofield_path(oneof_fields_path, j);
                const QoreHashNode* ofield_def = get_definition_hash(ofval, ofield_path, xsink);
                if (*xsink) {
                    return;
                }
                if (!ofield_def) {
                    continue;
                }
                if (check_definition_options(ofield_def, ofield_path, xsink)) {
                    return;
                }

                google::protobuf::FieldDescriptorProto* ofdp = msg->add_field();

                QoreValue oname = ofield_def->getKeyValue("name");
                if (!oname.isNullOrNothing()) {
                    QoreStringValueHelper oname_str(oname);
                    if (take_definition_string(**oname_str, "field name", "field names", path.size, xsink)) {
                        return;
                    }
                    ofdp->set_name(oname_str->c_str());
                }

                QoreValue onumber = ofield_def->getKeyValue("number");
                if (!onumber.isNullOrNothing()) {
                    int32_t ofield_number;
                    if (get_definition_int32(onumber, DefinitionPath(ofield_path, "number"), ofield_number, xsink)) {
                        return;
                    }
                    ofdp->set_number(ofield_number);
                }

                QoreValue otype = ofield_def->getKeyValue("type");
                if (!otype.isNullOrNothing()) {
                    QoreStringValueHelper otype_str(otype);
                    if (take_definition_string(**otype_str, "field type", "field types", path.size, xsink)) {
                        return;
                    }
                    bool ois_ref = false;
                    auto oftype = resolveFieldType(otype_str->c_str(), ois_ref);
                    if (ois_ref) {
                        ofdp->set_type_name(otype_str->c_str());
                    } else {
                        ofdp->set_type(oftype);
                    }
                }

                ofdp->set_label(google::protobuf::FieldDescriptorProto::LABEL_OPTIONAL);
                ofdp->set_oneof_index(oneof_index);
            }
        }
    }

    // Process nested enums
    QoreValue enums_val = msg_def->getKeyValue("enums");
    build_enums(enums_val, DefinitionPath(path, "enums"), [msg]() { return msg->add_enum_type(); }, xsink);
    if (*xsink) {
        return;
    }

    // Process nested messages
    QoreValue nested_val = msg_def->getKeyValue("nested_messages");
    if (!nested_val.isNullOrNothing()) {
        const DefinitionPath nested_path(path, "nested_messages");
        const QoreHashNode* nested = get_definition_hash(nested_val, nested_path, xsink);
        if (!nested) {
            return;
        }
        ConstHashIterator nhi(nested);
        while (nhi.next()) {
            google::protobuf::DescriptorProto* nested_msg = msg->add_nested_type();
            nested_msg->set_name(nhi.getKey());
            const DefinitionPath nested_msg_path(nested_path, nhi.getKey());
            const QoreHashNode* nested_def = get_definition_hash(nhi.get(), nested_msg_path, xsink);
            if (nested_def) {
                buildMessage(nested_msg, nested_def, nested_msg_path, depth + 1, xsink);
            }
            if (*xsink) {
                return;
            }
        }
    }
}

void QoreProtobufSchema::buildFromHash(const QoreHashNode* schema_def, ExceptionSink* xsink) {
    google::protobuf::FileDescriptorProto fdp;
    fdp.set_name("programmatic.proto");
    DefinitionSize size;
    if (check_definition_options(schema_def, DefinitionPath(size, "schema"), xsink)) {
        return;
    }

    // Set syntax
    QoreValue syntax_val = schema_def->getKeyValue("syntax");
    if (syntax_val.isNullOrNothing()) {
        fdp.set_syntax("proto3");
    } else {
        // note: the data helper reads an inline short string (ex: "proto3") without allocating
        QoreStringDataHelper syntax_str(syntax_val);
        if (!syntax_str) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "'syntax' must be a string; got type '%s' instead",
                syntax_val.getFullTypeName());
            return;
        }
        if (q_check_no_nul(syntax_str.c_str(), syntax_str.size(), "syntax", "syntax strings",
                "PROTOBUF-SCHEMA-ERROR", xsink)) {
            return;
        }
        fdp.set_syntax(syntax_str.c_str());
    }

    // Set package
    QoreValue pkg_val = schema_def->getKeyValue("package");
    if (!pkg_val.isNullOrNothing()) {
        QoreStringValueHelper pkg_str(pkg_val);
        if (check_definition_string(**pkg_str, "package name", "package names", xsink)) {
            return;
        }
        if (has_too_many_parts(pkg_str->c_str(), pkg_str->size())) {
            xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "the package name has more than %u parts", MaxNameParts);
            return;
        }
        if (size.addText(pkg_str->size(), xsink)) {
            return;
        }
        fdp.set_package(pkg_str->c_str());
        size.package = pkg_str->size();
    }

    // Process top-level enums
    QoreValue enums_val = schema_def->getKeyValue("enums");
    build_enums(enums_val, DefinitionPath(size, "enums"), [&fdp]() { return fdp.add_enum_type(); }, xsink);
    if (*xsink) {
        return;
    }

    // Process messages
    QoreValue msgs_val = schema_def->getKeyValue("messages");
    if (!msgs_val.isNullOrNothing()) {
        const DefinitionPath messages_path(size, "messages");
        const QoreHashNode* messages = get_definition_hash(msgs_val, messages_path, xsink);
        if (!messages) {
            return;
        }
        ConstHashIterator hi(messages);
        while (hi.next()) {
            google::protobuf::DescriptorProto* msg = fdp.add_message_type();
            msg->set_name(hi.getKey());
            const DefinitionPath msg_path(messages_path, hi.getKey());
            const QoreHashNode* msg_def = get_definition_hash(hi.get(), msg_path, xsink);
            if (msg_def) {
                buildMessage(msg, msg_def, msg_path, 1, xsink);
            }
            if (*xsink) {
                return;
            }
        }
    }

    // Process services
    QoreValue svcs_val = schema_def->getKeyValue("services");
    if (!svcs_val.isNullOrNothing()) {
        const DefinitionPath services_path(size, "services");
        const QoreHashNode* services = get_definition_hash(svcs_val, services_path, xsink);
        if (!services) {
            return;
        }
        ConstHashIterator shi(services);
        while (shi.next()) {
            google::protobuf::ServiceDescriptorProto* sdp = fdp.add_service();
            sdp->set_name(shi.getKey());
            const DefinitionPath svc_path(services_path, shi.getKey());
            const QoreHashNode* svc_def = get_definition_hash(shi.get(), svc_path, xsink);
            if (*xsink) {
                return;
            }
            if (!svc_def) {
                continue;
            }
            if (check_definition_options(svc_def, svc_path, xsink)) {
                return;
            }
            QoreValue methods_val = svc_def->getKeyValue("methods");
            if (methods_val.isNullOrNothing()) {
                continue;
            }
            const DefinitionPath methods_path(svc_path, "methods");
            const QoreListNode* methods = get_definition_list(methods_val, methods_path, xsink);
            if (!methods) {
                return;
            }
            for (size_t i = 0; i < methods->size(); ++i) {
                QoreValue mval = methods->retrieveEntry(i);
                const DefinitionPath method_path(methods_path, i);
                const QoreHashNode* method_def = get_definition_hash(mval, method_path, xsink);
                if (*xsink) {
                    return;
                }
                if (!method_def) {
                    continue;
                }
                if (check_definition_options(method_def, method_path, xsink)) {
                    return;
                }
                google::protobuf::MethodDescriptorProto* mdp = sdp->add_method();
                QoreValue mname = method_def->getKeyValue("name");
                if (!mname.isNullOrNothing()) {
                    QoreStringValueHelper mname_str(mname);
                    if (take_definition_string(**mname_str, "method name", "method names", size, xsink)) {
                        return;
                    }
                    mdp->set_name(mname_str->c_str());
                }
                QoreValue input = method_def->getKeyValue("input_type");
                if (!input.isNullOrNothing()) {
                    QoreStringValueHelper input_str(input);
                    if (take_definition_string(**input_str, "method input type", "method input types", size, xsink)) {
                        return;
                    }
                    mdp->set_input_type(input_str->c_str());
                }
                QoreValue output = method_def->getKeyValue("output_type");
                if (!output.isNullOrNothing()) {
                    QoreStringValueHelper output_str(output);
                    if (take_definition_string(**output_str, "method output type", "method output types",
                            size, xsink)) {
                        return;
                    }
                    mdp->set_output_type(output_str->c_str());
                }
                QoreValue cs = method_def->getKeyValue("client_streaming");
                if (!cs.isNullOrNothing()) {
                    mdp->set_client_streaming(cs.getAsBool());
                }
                QoreValue ss = method_def->getKeyValue("server_streaming");
                if (!ss.isNullOrNothing()) {
                    mdp->set_server_streaming(ss.getAsBool());
                }
            }
        }
    }

    // Build into descriptor pool
    if (check_parser_stack(1, xsink)) {
        return;
    }
    SchemaContents contents;
    std::string error;
    // the definition can only have options that protobuf defines
    CustomOptions custom;
    SchemaOptions schema_options(false, custom, [&error](const google::protobuf::UninterpretedOption*,
            std::string&& text) {
        error = std::move(text);
    });
    if (!SchemaChecker(contents, schema_options).check(fdp)) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR", "the schema definition is invalid: %s", error.c_str());
        return;
    }
    desc_error_collector = std::make_unique<DescriptorErrorCollector>();
    standalone_pool = std::make_unique<google::protobuf::DescriptorPool>(
        google::protobuf::DescriptorPool::generated_pool());

    file_desc = standalone_pool->BuildFileCollectingErrors(fdp, desc_error_collector.get());
    if (!file_desc) {
        xsink->raiseException("PROTOBUF-SCHEMA-ERROR",
            "failed to build schema from definition: %s",
            desc_error_collector->getErrors().c_str());
        return;
    }

    file_descs.push_back(file_desc);
    factory = std::make_unique<google::protobuf::DynamicMessageFactory>(standalone_pool.get());
}
