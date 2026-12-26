/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreProtobufSchema.h QoreProtobufSchema class definition */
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

#ifndef _QORE_PROTOBUF_SCHEMA_H
#define _QORE_PROTOBUF_SCHEMA_H

#include "protobuf-module.h"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/compiler/importer.h>

#include <map>
#include <string>
#include <memory>
#include <unordered_map>
#include <vector>

class DefinitionPath;
struct SchemaContents;

//! Where an element of a file is: the path of its field numbers and indexes, as in google.protobuf.SourceCodeInfo
struct SchemaPath {
    //! the element around this one, or nullptr if it is in the file itself
    const SchemaPath* outer;
    int field;
    int index;
    //! the number of the element in the CustomOptions object of its file, or -1 if it has none yet
    mutable int32_t node = -1;
};

//! The custom options of a file
/** A schema can have millions of elements with custom options, so the elements share the paths of the elements around
    them, and consecutive elements with the same options share these
*/
class CustomOptions {
public:
    //! Adds options
    /** @param path where the element is, or nullptr for the file
        @param data the serialized message with the options
    */
    DLLLOCAL void add(const SchemaPath* path, std::string&& data) {
        if (values.empty() || values.back() != data) {
            values.push_back(std::move(data));
        }
        elements.push_back({getNode(path), static_cast<int32_t>(values.size() - 1)});
    }

    DLLLOCAL bool empty() const {
        return elements.empty();
    }

    //! Adds the options to a file
    DLLLOCAL void restore(google::protobuf::FileDescriptorProto& file) const;

private:
    //! An element that has custom options, or that has such an element in it
    struct Node {
        //! the node of the element around this one, or -1 for the file
        int32_t outer;
        int32_t field;
        int32_t index;
    };

    struct Element {
        //! the node of the element, or -1 for the file
        int32_t node;
        //! the options in \a values
        int32_t value;
    };

    std::vector<Node> nodes;
    std::vector<Element> elements;
    std::vector<std::string> values;

    //! the recursion is limited by the nesting limit of the parser that made the messages (100 levels)
    DLLLOCAL int32_t getNode(const SchemaPath* path) {
        if (!path) {
            return -1;
        }
        if (path->node < 0) {
            const int32_t outer = getNode(path->outer);
            nodes.push_back({outer, path->field, path->index});
            path->node = static_cast<int32_t>(nodes.size() - 1);
        }
        return path->node;
    }

    //! Returns the message of an element
    DLLLOCAL google::protobuf::Message* getMessage(google::protobuf::FileDescriptorProto& file, int32_t node) const;
};

//! Wraps protobuf DescriptorPool + DynamicMessageFactory for dynamic proto schema handling
class QoreProtobufSchema : public AbstractPrivateData {
public:
    //! Constructor: load .proto file from the filesystem
    DLLLOCAL QoreProtobufSchema(const char* path, const char* proto_file, ExceptionSink* xsink);

    //! Constructor: parse .proto content from a string
    DLLLOCAL QoreProtobufSchema(const QoreString& proto_content, const char* filename,
        ExceptionSink* xsink);

    //! Constructor: build from serialized FileDescriptorProto data
    DLLLOCAL QoreProtobufSchema(const QoreListNode* serialized_fds, ExceptionSink* xsink);

    //! Constructor: build from a programmatic schema definition hash
    /** @param schema_def a hash defining messages, enums, and package info
        @param xsink exception sink
    */
    DLLLOCAL QoreProtobufSchema(const QoreHashNode* schema_def, ExceptionSink* xsink);

    DLLLOCAL ~QoreProtobufSchema();

    //! Get list of service definitions
    DLLLOCAL QoreListNode* getServices(ExceptionSink* xsink) const;

    //! Get list of message type names
    DLLLOCAL QoreListNode* getMessageTypes(ExceptionSink* xsink) const;

    //! Get a default (empty) message as a Qore hash
    DLLLOCAL QoreHashNode* getDefaultMessage(const char* type, ExceptionSink* xsink) const;

    //! Encode a Qore hash to protobuf binary
    DLLLOCAL BinaryNode* encode(const char* type, const QoreHashNode* data, ExceptionSink* xsink) const;

    //! Decode protobuf binary to a Qore hash
    DLLLOCAL QoreHashNode* decode(const char* type, const BinaryNode* data, ExceptionSink* xsink) const;

    //! Convert a Qore hash to JSON string representation (via protobuf)
    DLLLOCAL QoreStringNode* toJson(const char* type, const QoreHashNode* data, ExceptionSink* xsink) const;

    //! Parse JSON string to a Qore hash (via protobuf)
    DLLLOCAL QoreHashNode* fromJson(const char* type, const QoreString& json, ExceptionSink* xsink) const;

    //! Returns field-level metadata for a protobuf message type
    DLLLOCAL QoreHashNode* getMessageSchema(const char* type, ExceptionSink* xsink) const;

    //! Returns enum value names and numbers
    DLLLOCAL QoreHashNode* getEnumValues(const char* enum_type, ExceptionSink* xsink) const;

    //! Serializes all file descriptors to a list of binary data
    DLLLOCAL QoreListNode* serializeFileDescriptors(ExceptionSink* xsink) const;

    //! Serializes the file descriptor containing a given symbol and its transitive dependencies
    DLLLOCAL QoreListNode* serializeFileDescriptorForSymbol(const char* symbol,
        ExceptionSink* xsink) const;

    //! Serializes the file descriptor with the given filename and its transitive dependencies
    DLLLOCAL QoreListNode* serializeFileDescriptorByName(const char* filename,
        ExceptionSink* xsink) const;

    //! Returns the type name string for a protobuf field type
    DLLLOCAL static const char* fieldTypeName(google::protobuf::FieldDescriptor::Type type);

#ifndef QORE_PROTOBUF_V22_PLUS
    //! Returns the label string for a protobuf field label
    DLLLOCAL static const char* fieldLabelName(google::protobuf::FieldDescriptor::Label label);
#endif

private:
    //! Find a message descriptor by fully-qualified name
    DLLLOCAL const google::protobuf::Descriptor* findMessageDescriptor(const char* type,
        ExceptionSink* xsink) const;

    //! What is known of a message type that has a prototype
    struct PrototypeInfo {
        //! the number of types in the longest chain of types that starts with the type; at least the depth of the
        //! recursion of protobuf when it creates the prototypes of the type in another factory
        size_t depth;
        //! a message of the type can have a google.protobuf.Any value
        bool any;
        //! a message of the type must be checked before it is converted to JSON (see \ref prepareJson())
        bool check_json;
        //! the type is or contains a type that protobuf cannot convert from or to JSON because of its definition
        bool bad_json;
        //! a message of the type can miss a required field, also in a message that it has
        bool required;
        //! a message of the type can have a google.protobuf.FieldMask value, not counting google.protobuf.Any values
        bool field_mask;

        //! adds what is known of a type that a type contains
        DLLLOCAL void add(const PrototypeInfo& contained) {
            depth = depth > contained.depth ? depth : contained.depth;
            any = any || contained.any;
            check_json = check_json || contained.check_json;
            bad_json = bad_json || contained.bad_json;
            required = required || contained.required;
            field_mask = field_mask || contained.field_mask;
        }
    };

    //! What \ref prepareJson() has found while it checks one message, so that it looks up each type only once
    struct JsonCheck {
        const QoreProtobufSchema& schema;
        //! where protobuf finds the types that it looks up by name
        const google::protobuf::DescriptorPool* pool;
        std::unordered_map<const google::protobuf::Descriptor*, const PrototypeInfo*> types;
        //! the last type URL of a google.protobuf.Any value, and its type
        std::string type_url;
        const google::protobuf::Descriptor* type = nullptr;
        //! where \ref type was looked up
        const google::protobuf::DescriptorPool* type_pool = nullptr;

        DLLLOCAL JsonCheck(const QoreProtobufSchema& schema, const google::protobuf::DescriptorPool* pool)
                : schema(schema), pool(pool) {
        }

        //! Returns what is known of a type, or nullptr if an exception was raised
        DLLLOCAL const PrototypeInfo* getInfo(const google::protobuf::Descriptor* desc, ExceptionSink* xsink);

        //! Returns the type that protobuf finds for the type URL of a google.protobuf.Any value, or nullptr
        /** @param any the type of the google.protobuf.Any message
            @param url the type URL
        */
        DLLLOCAL const google::protobuf::Descriptor* findType(const google::protobuf::Descriptor* any,
            const std::string& url);
    };

    //! Creates the prototypes of a message type and of all types that it contains, the innermost ones first
    /** protobuf calls itself for the type of a field when it creates a prototype, also later when a message is filled
        or parsed, and does not limit the depth (qore#9716).  With this order it finds the prototypes of the types that
        a type contains, and calls itself only for types that contain each other, for which the thread's stack is
        checked.

        @return 0 for OK, -1 if an exception was raised

        @note called with \ref prototype_lock held
    */
    DLLLOCAL int createPrototypes(const google::protobuf::Descriptor* desc, ExceptionSink* xsink) const;

    //! Checks the thread's stack and the types before a message is converted from or to JSON
    /** Some versions of protobuf create the prototype of the type that a google.protobuf.Any value names in a factory
        of their own then, without the order of createPrototypes().

        protobuf finds types by their names, and expects its own definitions of some of them.  When it parses JSON, the
        types that are used are known only afterwards, so a type that can have a message of a type with another
        definition is refused; for the conversion to JSON, prepareJson() checks the messages themselves.

        @param desc the type
        @param info what is known of the type
        @param parse the message is converted from JSON
        @param xsink Qore-language exceptions are raised here

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkJson(const google::protobuf::Descriptor* desc, const PrototypeInfo& info, bool parse,
        ExceptionSink* xsink) const;

    //! Raises the exception for a type that protobuf cannot convert from or to JSON because of its definition
    /** @return -1
    */
    DLLLOCAL static int raiseJsonTypeError(const google::protobuf::Descriptor* desc, ExceptionSink* xsink);

    //! Checks a message that is converted to JSON for what protobuf cannot write, and limits the nesting of Any values
    /** The value of a google.protobuf.Any message is a serialized message, which can have other such values.  protobuf
        counts the levels in each value from 0 when it writes JSON, so only the size of the data limited its recursion
        (qore#9716).  Here each value is a level as a message in a field is.

        The check holds only if protobuf reads the same messages in the data, so groups (before protobuf v22) and
        messages of types for which protobuf finds or expects another definition are refused.

        @param msg the message; the values that can have other google.protobuf.Any values are serialized again
        @param info what is known of the type of the message
        @param xsink Qore-language exceptions are raised here

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int prepareJson(google::protobuf::Message& msg, const PrototypeInfo& info, ExceptionSink* xsink) const;

    //! Checks a message at any level; its type must be checked (see PrototypeInfo::check_json)
    DLLLOCAL int prepareJson(google::protobuf::Message& msg, int depth, const PrototypeInfo& info, JsonCheck& check,
        ExceptionSink* xsink) const;

    //! Create a prototype message for a descriptor
    /** @param desc the type
        @param xsink Qore-language exceptions are raised here
        @param info set to what is known of the type; the entry is never changed or removed

        @return the prototype, or nullptr if an exception was raised
    */
    DLLLOCAL const google::protobuf::Message* getPrototype(
        const google::protobuf::Descriptor* desc, ExceptionSink* xsink, const PrototypeInfo** info = nullptr) const;

    //! Get the descriptor pool (works for all constructor types)
    DLLLOCAL const google::protobuf::DescriptorPool* getPool() const;

    //! the hashes with the values of enums, which are not referenced here
    typedef std::unordered_map<const google::protobuf::EnumDescriptor*, const QoreHashNode*> enum_map_t;

    //! Returns a hash with the values of an enum
    DLLLOCAL static QoreHashNode* getEnumHash(const google::protobuf::EnumDescriptor* edesc, ExceptionSink* xsink);

    //! Build a field info hash for getMessageSchema()
    /** @param field the field
        @param enums the hashes of the enums of the other fields of the type, which must have a reference; the hash of
        the field's enum is added
        @param xsink Qore-language exceptions are raised here
    */
    DLLLOCAL QoreHashNode* buildFieldInfo(const google::protobuf::FieldDescriptor* field, enum_map_t& enums,
        ExceptionSink* xsink) const;

    //! Build service info for a service descriptor
    DLLLOCAL QoreHashNode* buildServiceInfo(const google::protobuf::ServiceDescriptor* svc,
        ExceptionSink* xsink) const;

    //! Serializes one file descriptor with its custom options; returns nullptr if an exception was raised
    DLLLOCAL BinaryNode* serializeFile(const google::protobuf::FileDescriptor* fd, ExceptionSink* xsink) const;

    //! Serialize a single file descriptor and its transitive dependencies
    DLLLOCAL QoreListNode* serializeFileWithDeps(const google::protobuf::FileDescriptor* fd,
        ExceptionSink* xsink) const;

    //! Build a FileDescriptorProto from a Qore hash schema definition
    DLLLOCAL void buildFromHash(const QoreHashNode* schema_def, ExceptionSink* xsink);

    //! Build a DescriptorProto (message) from a Qore hash
    /** @param msg the message to build
        @param msg_def the definition of the message
        @param path the location of the definition in the schema definition, for error messages
        @param depth the nesting depth of the message, starting with 1
        @param xsink Qore-language exceptions are raised here
    */
    DLLLOCAL void buildMessage(google::protobuf::DescriptorProto* msg,
        const QoreHashNode* msg_def, const DefinitionPath& path, unsigned depth, ExceptionSink* xsink);

    //! Error collector for protobuf parser errors
    class ErrorCollector : public google::protobuf::compiler::MultiFileErrorCollector {
    public:
#ifdef QORE_PROTOBUF_V22_PLUS
        void RecordError(absl::string_view filename, int line, int column,
            absl::string_view message) override;
        void RecordWarning(absl::string_view filename, int line, int column,
            absl::string_view message) override;
#else
        void AddError(const std::string& filename, int line, int column,
            const std::string& message) override;
        void AddWarning(const std::string& filename, int line, int column,
            const std::string& message) override;
#endif

        DLLLOCAL void add(std::string&& error);

        //! Counts an error that is not recorded, as errors are ignored now or there are too many; its text can be long
        /** @return false if the error must be recorded with add()
        */
        DLLLOCAL bool addUnrecorded();

        std::string getErrors() const;
        bool hasErrors() const { return !errors.empty(); }

        //! Returns the number of all errors, including those that were not recorded because there were too many
        DLLLOCAL size_t size() const {
            return count;
        }

        //! Sets if the next errors are ignored
        DLLLOCAL void ignore(bool ign) {
            ignored = ign;
        }

    private:
        std::vector<std::string> errors;
        size_t count = 0;
        bool ignored = false;
    };

    //! Source tree for string-based proto loading
    class StringSourceTree : public google::protobuf::compiler::SourceTree {
    public:
        void addFile(const std::string& filename, const std::string& content);
#ifdef QORE_PROTOBUF_V22_PLUS
        google::protobuf::io::ZeroCopyInputStream* Open(absl::string_view filename) override;
#else
        google::protobuf::io::ZeroCopyInputStream* Open(const std::string& filename) override;
#endif
        std::string GetLastErrorMessage() override;

    private:
        std::map<std::string, std::string> files;
        std::string last_error;
    };

    class CheckedInputStream;

    //! Gives the parser the files of another source tree after a check of their nesting (qore#9716)
    /** Files are read only while the schema is created
    */
    class CheckedSourceTree : public google::protobuf::compiler::SourceTree {
    public:
        DLLLOCAL CheckedSourceTree(google::protobuf::compiler::SourceTree& source, ErrorCollector& errors)
                : source(&source), errors(errors) {
        }

        //! Sets where exceptions are raised while files are loaded
        DLLLOCAL void setLoading(ExceptionSink* xs) {
            xsink = xs;
        }

        //! No more files are loaded
        DLLLOCAL void endLoading() {
            xsink = nullptr;
            texts.clear();
        }

#ifdef QORE_PROTOBUF_V22_PLUS
        DLLLOCAL google::protobuf::io::ZeroCopyInputStream* Open(absl::string_view filename) override;
#else
        DLLLOCAL google::protobuf::io::ZeroCopyInputStream* Open(const std::string& filename) override;
#endif
        DLLLOCAL std::string GetLastErrorMessage() override;

        //! Clears the error of the last file that could not be read
        DLLLOCAL void clearLastError() {
            last_error.clear();
        }

    private:
        google::protobuf::compiler::SourceTree* source;
        ErrorCollector& errors;
        ExceptionSink* xsink = nullptr;
        std::string last_error;
        //! the number of files that protobuf asked for
        size_t files = 0;
        //! the files that were read, by their names
        std::map<std::string, std::string> texts;
    };

    //! Parses the files of a source tree for a descriptor pool and checks them before the pool builds them (qore#9716)
    class SchemaDatabase : public google::protobuf::DescriptorDatabase {
    private:
        template <typename T>
        struct FirstArgument;

        template <typename C, typename A, typename... R>
        struct FirstArgument<bool (C::*)(A, R...)> {
            using type = A;
        };

    public:
        //! The type of a name in the calls of protobuf: a std::string reference or a string view, by its release
        using name_arg_t = FirstArgument<decltype(&google::protobuf::DescriptorDatabase::FindFileByName)>::type;

        /** @param source the files
            @param errors errors are added here
            @param contents what the files have is added here until endLoading() is called
            @param custom the custom options of the files are added here
        */
        DLLLOCAL SchemaDatabase(CheckedSourceTree& source, ErrorCollector& errors, SchemaContents& contents,
            std::map<std::string, CustomOptions>& custom);

        DLLLOCAL bool FindFileByName(name_arg_t filename,
            google::protobuf::FileDescriptorProto* output) override;
        DLLLOCAL bool FindFileContainingSymbol(name_arg_t symbol_name,
            google::protobuf::FileDescriptorProto* output) override;
        DLLLOCAL bool FindFileContainingExtension(name_arg_t containing_type, int field_number,
            google::protobuf::FileDescriptorProto* output) override;

        //! Returns the error collector for the pool, which adds the line of each error
        DLLLOCAL google::protobuf::DescriptorPool::ErrorCollector* getErrorCollector() {
            return database.GetValidationErrorCollector();
        }

        //! No more files are loaded
        DLLLOCAL void endLoading() {
            contents = nullptr;
        }

    private:
        CheckedSourceTree& source;
        ErrorCollector& errors;
        google::protobuf::compiler::SourceTreeDescriptorDatabase database;
        SchemaContents* contents;
        std::map<std::string, CustomOptions>& custom;
    };

    //! Builds a file and the files that it imports and sets \ref file_desc
    /** @return 0 for OK, also if protobuf refused the file (\ref file_desc is then nullptr and \ref error_collector
        has the errors), or -1 if an exception was raised
    */
    DLLLOCAL int importFile(google::protobuf::compiler::SourceTree& source, const char* filename,
        ExceptionSink* xsink);

    //! Builds descriptors in the order of their dependencies and adds them to \ref file_descs
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int buildFiles(const std::vector<google::protobuf::FileDescriptorProto>& protos, ExceptionSink* xsink);

    //! Checks the groups of a schema that was built; the types of all other fields were checked before
    /** @param roots the files of the schema; the files that they import are found
        @param contents what the descriptors have
        @param xsink Qore-language exceptions are raised here

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkSchema(const std::vector<const google::protobuf::FileDescriptor*>& roots,
        const SchemaContents& contents, ExceptionSink* xsink) const;

    //! Descriptor database error collector for BuildFile
    class DescriptorErrorCollector : public google::protobuf::DescriptorPool::ErrorCollector {
    public:
#ifdef QORE_PROTOBUF_V22_PLUS
        void RecordError(absl::string_view filename, absl::string_view element_name,
            const google::protobuf::Message* descriptor, ErrorLocation location,
            absl::string_view message) override;
#else
        void AddError(const std::string& filename, const std::string& element_name,
            const google::protobuf::Message* descriptor, ErrorLocation location,
            const std::string& message) override;
#endif
        std::string getErrors() const;
        bool hasErrors() const { return !errors.empty(); }

    private:
        std::vector<std::string> errors;
    };

    std::unique_ptr<google::protobuf::compiler::DiskSourceTree> disk_source_tree;
    std::unique_ptr<StringSourceTree> string_source_tree;
    //! refers to one of the source trees above
    std::unique_ptr<CheckedSourceTree> checked_source_tree;
    std::unique_ptr<ErrorCollector> error_collector;
    //! gives \ref standalone_pool the files of \ref checked_source_tree
    std::unique_ptr<SchemaDatabase> schema_database;

    //! The descriptors of the schema
    /** @note Must be declared before \c factory so that the factory is destroyed
        first -- the factory's cached DynamicMessage objects reference descriptors
        in the pool.
    */
    std::unique_ptr<google::protobuf::DescriptorPool> standalone_pool;
    std::unique_ptr<DescriptorErrorCollector> desc_error_collector;

    std::unique_ptr<google::protobuf::DynamicMessageFactory> factory;
    //! protects the members below
    mutable QoreThreadLock prototype_lock;
    //! the message types that have a prototype in \ref factory, as all types that they contain have
    mutable std::unordered_map<const google::protobuf::Descriptor*, PrototypeInfo> prototypes;
    //! the largest PrototypeInfo::depth of all types, or 0 if not known yet
    mutable size_t json_depth = 0;
    //! a type with PrototypeInfo::bad_json set, or one of protobuf whose name has another meaning in the schema, if any
    /** known when \ref json_depth is
    */
    mutable const google::protobuf::Descriptor* bad_json_type = nullptr;

    //! The custom options of each file that has any, by the name of the file; protobuf does not get them (qore#9716)
    std::map<std::string, CustomOptions> custom_options;

    //! All file descriptors loaded (for multi-file descriptor constructor)
    std::vector<const google::protobuf::FileDescriptor*> file_descs;

    const google::protobuf::FileDescriptor* file_desc = nullptr;
};

#endif // _QORE_PROTOBUF_SCHEMA_H
