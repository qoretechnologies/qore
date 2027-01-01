# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Hl7v2Schema.qc HL7 v2 schema loading, generation, and validation support

/*  Hl7v2Schema.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Hl7v2Util module namespace
public namespace Hl7v2Util {
    #! HL7 v2 schema field usage codes
    public enum Hl7v2SchemaUsage : string {
        Required = "R",
        Optional = "O",
        Conditional = "C",
    }

    #! HL7 v2 schema validation issue severity
    public enum Hl7v2ValidationSeverity : string {
        Error = "error",
        Warning = "warning",
    }

    #! HL7 v2 generated schema metadata
    public hashdecl Hl7v2SchemaMeta {
        string version;
        *string source;
        *string generated_from;
        *string generator;
        *string license;
        *string note;
    }

    #! HL7 v2 segment field definition
    public hashdecl Hl7v2FieldDef {
        int position;
        string name;
        string datatype;
        string usage;
        int min;
        string max_repetitions;
        bool repeating;
        *int max_length;
        *string desc;
    }

    #! HL7 v2 segment definition
    public hashdecl Hl7v2SegmentDef {
        string tag;
        string name;
        list<hash<Hl7v2FieldDef>> fields;
        *string desc;
    }

    #! HL7 v2 schema data hash format
    public hashdecl Hl7v2SchemaData {
        string version;
        hash<Hl7v2SchemaMeta> meta;
        hash<string, hash<Hl7v2SegmentDef>> segments;
    }

    #! HL7 v2 schema validation issue
    public hashdecl Hl7v2ValidationIssue {
        string severity;
        string code;
        string message;
        *string segment;
        *int segment_index;
        *int field;
        *string address;
    }

    #! Converts a value to a string without leaking message payloads in exceptions
    string sub hl7v2_schema_to_string(auto val) {
        return val === NOTHING ? "" : string(val);
    }

    #! Converts a value to an int for schema normalization
    int sub hl7v2_schema_to_int(auto val) {
        if (val === NOTHING) {
            return 0;
        }
        if (val.typeCode() == NT_INT) {
            return val;
        }

        string s = trim(string(val));
        if (s !~ /^-?\d+$/) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid integer value in HL7 v2 schema: %y", s);
        }
        return int(s);
    }

    #! Converts a value to a bool for schema normalization
    bool sub hl7v2_schema_to_bool(auto val) {
        if (val === NOTHING) {
            return False;
        }
        if (val.typeCode() == NT_BOOLEAN) {
            return val;
        }

        string s = tolower(trim(string(val)));
        if (s == "true" || s == "1") {
            return True;
        }
        if (s == "false" || s == "0" || !s) {
            return False;
        }
        throw "HL7V2-SCHEMA-ERROR", sprintf("invalid boolean value in HL7 v2 schema: %y", s);
    }

    #! Normalizes a field usage code
    string sub hl7v2_normalize_usage(auto usage, int min) {
        string u = hl7v2_schema_to_string(usage);
        if (!u) {
            return min > 0 ? Hl7v2SchemaUsage::Required : Hl7v2SchemaUsage::Optional;
        }
        if (u != Hl7v2SchemaUsage::Required && u != Hl7v2SchemaUsage::Optional
            && u != Hl7v2SchemaUsage::Conditional) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid HL7 v2 field usage code: %y", u);
        }
        return u;
    }

    #! Normalizes a field definition hash
    hash<Hl7v2FieldDef> sub hl7v2_normalize_field_def(hash val, int fallback_position) {
        int position = hl7v2_schema_to_int(val.position ?? fallback_position);
        if (position < 1) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid HL7 v2 field position: %d", position);
        }

        int min = hl7v2_schema_to_int(val.min);
        if (min < 0) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid minimum cardinality for field %d", position);
        }

        string max_repetitions = hl7v2_schema_to_string(val.max_repetitions ?? val.max ?? "1");
        if (!max_repetitions) {
            max_repetitions = "1";
        }
        if (max_repetitions != "*" && max_repetitions !~ /^\d+$/) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid maximum cardinality for field %d: %y",
                position, max_repetitions);
        }
        if (max_repetitions != "*" && int(max_repetitions) < min) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("maximum cardinality is below minimum for field %d", position);
        }

        int max_length = hl7v2_schema_to_int(val.max_length);
        if (max_length < 0) {
            throw "HL7V2-SCHEMA-ERROR", sprintf("invalid maximum length for field %d: %d", position, max_length);
        }
        return <Hl7v2FieldDef>{
            "position": position,
            "name": hl7v2_schema_to_string(val.name),
            "datatype": hl7v2_schema_to_string(val.datatype),
            "usage": hl7v2_normalize_usage(val.usage, min),
            "min": min,
            "max_repetitions": max_repetitions,
            "repeating": val.repeating === NOTHING ? max_repetitions != "1" : hl7v2_schema_to_bool(val.repeating),
            "max_length": max_length > 0 ? max_length : NOTHING,
            "desc": val.desc ? hl7v2_schema_to_string(val.desc) : NOTHING,
        };
    }

    #! Normalizes a segment definition hash
    hash<Hl7v2SegmentDef> sub hl7v2_normalize_segment_def(hash val, string key) {
        string tag = hl7v2_schema_to_string(val.tag ?? key);
        Hl7v2Base::validateSegmentTag(tag);

        list<hash<Hl7v2FieldDef>> fields = ();
        int position = 0;
        if (val.fields) {
            foreach auto field in (val.fields) {
                ++position;
                push fields, hl7v2_normalize_field_def(cast<hash>(field), position);
            }
        }

        return <Hl7v2SegmentDef>{
            "tag": tag,
            "name": hl7v2_schema_to_string(val.name),
            "fields": fields,
            "desc": val.desc ? hl7v2_schema_to_string(val.desc) : NOTHING,
        };
    }

    #! HL7 v2 schema container and structural validator
    public class Hl7v2Schema {
        public {
            string version;
            hash<Hl7v2SchemaMeta> meta;
            hash<string, hash<Hl7v2SegmentDef>> segments;
        }

        #! Creates an empty schema for the given version
        constructor(string version) {
            if (!version) {
                throw "HL7V2-SCHEMA-ERROR", "HL7 v2 schema version must not be empty";
            }
            self.version = version;
            meta = <Hl7v2SchemaMeta>{"version": version};
            segments = new hash<string, hash<Hl7v2SegmentDef>>();
        }

        #! Creates a schema from a normalized or generated hash
        constructor(hash data) {
            hash<auto> meta_data = data.meta ?? {};
            version = hl7v2_schema_to_string(data.version ?? meta_data.version);
            if (!version) {
                throw "HL7V2-SCHEMA-ERROR", "HL7 v2 schema version must not be empty";
            }

            meta = <Hl7v2SchemaMeta>{
                "version": version,
                "source": meta_data.source,
                "generated_from": meta_data.generated_from,
                "generator": meta_data.generator,
                "license": meta_data.license,
                "note": meta_data.note,
            };
            segments = new hash<string, hash<Hl7v2SegmentDef>>();
            if (data.segments) {
                foreach string key in (keys data.segments) {
                    hash<Hl7v2SegmentDef> def = hl7v2_normalize_segment_def(cast<hash>(data.segments{key}), key);
                    segments{def.tag} = def;
                }
            }
        }

        #! Returns schema data as a serializable hash
        hash<Hl7v2SchemaData> toHash() {
            return <Hl7v2SchemaData>{
                "version": version,
                "meta": meta,
                "segments": segments,
            };
        }

        #! Returns True if the schema defines the segment tag
        bool hasSegment(string tag) {
            return exists segments{tag};
        }

        #! Returns a segment definition or NOTHING
        *hash<Hl7v2SegmentDef> getSegmentDef(string tag) {
            return segments{tag};
        }

        #! Returns sorted segment tags
        list<string> getSegmentTags() {
            return sort(keys segments);
        }

        #! Validates parsed message data against the schema
        list<hash<Hl7v2ValidationIssue>> validateMessage(hash<Hl7v2MessageInfo> message,
                *hash<auto> opts = NOTHING) {
            # a plain copy without a hashdecl, as reading a member that a typed hash does not declare raises an
            # exception (qore#10260)
            hash<auto> h += opts;
            bool allow_unknown_segments = h.allow_unknown_segments ?? True;
            bool allow_z_segments = h.allow_z_segments ?? True;
            bool validate_required_fields = h.validate_required_fields ?? True;
            bool validate_field_count = h.validate_field_count ?? True;
            bool validate_repetitions = h.validate_repetitions ?? True;
            bool validate_lengths = h.validate_lengths ?? True;

            list<hash<Hl7v2ValidationIssue>> issues = ();
            foreach hash<Hl7v2Segment> segment in (message.segments) {
                *hash<Hl7v2SegmentDef> def = getSegmentDef(segment.tag);
                if (!def) {
                    if (segment.tag =~ /^Z/ && allow_z_segments) {
                        continue;
                    }
                    if (!allow_unknown_segments) {
                        push issues, makeIssue(Hl7v2ValidationSeverity::Error, "unknown-segment",
                            sprintf("segment %s is not defined in HL7 v2 schema %s", segment.tag, version),
                            segment, NOTHING);
                    }
                    continue;
                }

                hash<Hl7v2SegmentDef> segment_def = cast<hash<Hl7v2SegmentDef>>(def);
                issues += validateSegment(segment, segment_def, validate_required_fields, validate_field_count,
                    validate_repetitions, validate_lengths);
            }
            return issues;
        }

        #! Parses and validates message text against the schema
        list<hash<Hl7v2ValidationIssue>> validateMessageText(string data, *hash<auto> opts = NOTHING) {
            Hl7v2Base base();
            return validateMessage(base.parseMessage(data), opts);
        }

        #! Throws if message validation returns any error issues
        assertValidMessage(hash<Hl7v2MessageInfo> message, *hash<auto> opts = NOTHING) {
            list<hash<Hl7v2ValidationIssue>> issues = validateMessage(message, opts);
            list<string> errors = ();
            foreach hash<Hl7v2ValidationIssue> issue in (issues) {
                if (issue.severity == Hl7v2ValidationSeverity::Error) {
                    push errors, sprintf("%s: %s", issue.code, issue.message);
                }
            }
            if (errors) {
                throw "HL7V2-VALIDATION-ERROR",
                    sprintf("HL7 v2 message failed schema %s validation: %s", version, errors.join("; "));
            }
        }

        private list<hash<Hl7v2ValidationIssue>> validateSegment(hash<Hl7v2Segment> segment,
                hash<Hl7v2SegmentDef> def, bool validate_required_fields,
                bool validate_field_count, bool validate_repetitions, bool validate_lengths) {
            list<hash<Hl7v2ValidationIssue>> issues = ();
            if (validate_field_count && segment.fields.size() > def.fields.size()) {
                push issues, makeIssue(Hl7v2ValidationSeverity::Error, "unexpected-field",
                    sprintf("segment %s has field %d, but schema %s defines only %d fields",
                        segment.tag, segment.fields.size(), version, def.fields.size()),
                    segment, segment.fields.size());
            }

            foreach hash<Hl7v2FieldDef> field_def in (def.fields) {
                int offset = field_def.position - 1;
                bool has_field = offset >= 0 && offset < segment.fields.size();
                bool empty = !has_field || !segment.fields[offset].raw;
                bool required = field_def.min > 0 || field_def.usage == Hl7v2SchemaUsage::Required
                    || field_def.usage == "R";
                if (validate_required_fields && required && empty) {
                    push issues, makeIssue(Hl7v2ValidationSeverity::Error, "missing-required-field",
                        sprintf("%s-%d (%s) is required by schema %s", segment.tag, field_def.position,
                            field_def.name, version), segment, field_def.position);
                    continue;
                }
                if (!has_field) {
                    continue;
                }
                hash<Hl7v2Field> field_value = segment.fields[offset];
                if (validate_repetitions) {
                    *hash<Hl7v2ValidationIssue> issue = validateFieldRepetitions(segment, field_value, field_def);
                    if (issue) {
                        push issues, issue;
                    }
                }
                if (validate_lengths && field_def.max_length) {
                    *hash<Hl7v2ValidationIssue> issue = validateFieldLength(segment, field_value, field_def);
                    if (issue) {
                        push issues, issue;
                    }
                }
            }
            return issues;
        }

        private *hash<Hl7v2ValidationIssue> validateFieldRepetitions(hash<Hl7v2Segment> segment,
                hash<Hl7v2Field> field, hash<Hl7v2FieldDef> field_def) {
            int count = field.repetitions.size();
            if (field_def.max_repetitions != "*" && count > int(field_def.max_repetitions)) {
                return makeIssue(Hl7v2ValidationSeverity::Error, "too-many-repetitions",
                    sprintf("%s-%d (%s) has %d repetitions; schema %s allows %s", segment.tag,
                        field_def.position, field_def.name, count, version, field_def.max_repetitions),
                    segment, field_def.position);
            }
            return NOTHING;
        }

        private *hash<Hl7v2ValidationIssue> validateFieldLength(hash<Hl7v2Segment> segment,
                hash<Hl7v2Field> field, hash<Hl7v2FieldDef> field_def) {
            foreach auto repetition in (field.repetitions) {
                string value = flattenFieldValue(repetition);
                if (value.length() > field_def.max_length) {
                    return makeIssue(Hl7v2ValidationSeverity::Error, "field-too-long",
                        sprintf("%s-%d (%s) length %d exceeds schema maximum %d", segment.tag,
                            field_def.position, field_def.name, value.length(), field_def.max_length),
                        segment, field_def.position);
                }
            }
            return NOTHING;
        }

        private string flattenFieldValue(auto value) {
            if (value.typeCode() != NT_LIST) {
                return string(value);
            }
            list<string> values = ();
            foreach auto child in (value) {
                push values, flattenFieldValue(child);
            }
            return values.join("");
        }

        private hash<Hl7v2ValidationIssue> makeIssue(string severity, string code, string message,
                hash<Hl7v2Segment> segment, *int field) {
            return <Hl7v2ValidationIssue>{
                "severity": severity,
                "code": code,
                "message": message,
                "segment": segment.tag,
                "segment_index": segment.index,
                "field": field,
                "address": field ? sprintf("%s-%d", segment.tag, field) : segment.tag,
            };
        }
    }

    #! HL7 v2 schema registry
    public class Hl7v2SchemaRegistry {
        private:internal {
            # private:internal: the registry is process-wide, so that only this class changes it (qore#8245)
            static hash<string, Hl7v2Schema> schema_cache = {};
        }

        private:internal {
            static Mutex schema_mutex();

            #! The schemes of the locations that are cached; the value tells if a request can use TLS
            /** All the settings of such a location are in its text.  A location with another scheme is read each time,
                in particular a \c conn:// location, whose settings are those that the connection with the name has
                when the location is read.
            */
            const CachedLocationSchemes = {
                "data": False,
                "file": False,
                "ftp": False,
                "ftps": True,
                "http": True,
                "https": True,
                "rest": True,
                "rests": True,
                "sftp": False,
            };

            #! The options that name a file, or another location, that the read of a location uses
            const FileOptions = (
                "ssh2_private_key", "ssh2_public_key", "ssl_cert_path", "ssl_key_path", "swagger",
            );
        }

        #! Loads a schema from a Qore value file
        /** The file is read with Hl7v2SchemaValueSerializer::deserialize(), which reads the files that
            Hl7v2SchemaValueSerializer::serializeSchema() writes.

            For code that may change the process-wide cache and that no sandboxed code calls (see
            @ref Qore::SandboxManager::recordsCreationProvenance()
            "SandboxManager::recordsCreationProvenance()"), the schema is cached for every caller: it is published
            (registered process-wide and frozen; see @ref Qore::SandboxManager::freezePublishedObjects()
            "SandboxManager::freezePublishedObjects()") before it is stored, so that restricted code cannot change,
            delete, copy or serialize it, and code that a trusted (governed) sandbox governs cannot delete it; other
            code reads the file itself and gets a schema of its own, which is not cached

            Local files and locations whose settings are all in the location string are cached; a schema of a remote
            location is cached for the process-wide TLS verification mode that it is read in (see
            @ref Qore::set_global_tls_verify_mode() "set_global_tls_verify_mode()").  A schema of a \c conn://
            location, of a location with an option whose value is read from another location, evaluated or a relative
            path, or of a scheme that is not one of the \c FileLocationHandler module is read each time and not cached,
            as the same location can give another server or other settings later; keep the schema returned to use it
            again.  The same applies to a schema of an \c https:// or \c rests:// location that came through a redirect
            to an HTTP address, also if the last address is an HTTPS address again; with \a reload, a schema that was
            cached for the location before then stays cached, and later calls without \a reload return that one.  A
            relative path is that of a file in the current directory of the call.

            @throw SANDBOX-REGISTRATION-ERROR the publication of the schema was refused; nothing is cached
            @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock of the schema, so that it cannot be published;
            nothing is cached
        */
        public static Hl7v2Schema loadFile(string path, bool reload = False) {
            # the cache is process-wide: sandboxed code reads the file itself, with its own policy, and neither gets a
            # schema that other code cached nor caches one for other code (qore#6747); any manager: a cache built on
            # the caller's thread (qore#7838), also when sandboxed code calls this through a function or a closure of
            # the host, or through an object of the host that it was given: a schema that is read for it records its
            # sandbox, so that its publication would be refused (qore#8245): the decision is the rule by which a new
            # object records it (SandboxManager::recordsCreationProvenance()); parse options alone restrict nothing here
            *hash<string, string> info;
            if (DataProvider::mayRegisterShared() && !SandboxManager::recordsCreationProvenance()) {
                info = Hl7v2SchemaRegistry::getCacheInfo(path);
            }
            if (!info) {
                return new Hl7v2Schema(cast<hash>(Hl7v2SchemaValueSerializer::deserialize(
                    FileLocationHandler::getTextFileFromLocation(path))));
            }
            string key = info.key;
            if (!reload) {
                AutoLock al(schema_mutex);
                if (schema_cache{key}) {
                    return schema_cache{key};
                }
            }

            hash<FileTextResult> contents = FileLocationHandler::getTextResourceFromLocation(info.location);
            hash data = cast<hash>(Hl7v2SchemaValueSerializer::deserialize(contents.text));
            Hl7v2Schema schema(data);
            # a schema of an HTTPS location that came through an HTTP address is the caller's own
            if (info.location =~ /^(https|rests):/
                && !FileLocationHandler::isHttpsOnly(contents.effective_location, contents.redirects)) {
                return schema;
            }
            # a cached schema is used by every caller: it is published (registered, and frozen) before it is stored,
            # outside of the registry's lock, so that restricted code cannot change, delete, copy or serialize it; a
            # refused publication stores nothing (issues #7683, #8245)
            Hl7v2SchemaRegistry::publish(schema);

            AutoLock al(schema_mutex);
            schema_cache{key} = schema;
            return schema;
        }

        #! Returns the key of a location in the cache and the location to read for it
        /** The process-wide TLS verification mode is read once, for both: a schema that is cached for the strict mode
            is read with \c ssl_verify_cert set, so that a change of the mode during the read does not matter.  An
            option of the location itself is not changed.  The current directory is read once as well: a relative path
            of a file is made absolute with it, for both.

            @return a hash with the keys \c key and \c location, or @ref nothing if the location is not cached
        */
        private:internal static *hash<string, string> getCacheInfo(string path) {
            # the option string, as FileLocationHandler takes it
            *string opt_str = (path =~ x/(\{.*\})$/)[0];
            # the value of an option can come from another location or an expression
            if (opt_str =~ /\$|%EVAL=/) {
                return;
            }
            *string scheme = (path =~ x/^([A-Za-z0-9_][A-Za-z0-9_+.-]*):\/\//)[0];
            if (!scheme) {
                *string file = Hl7v2SchemaRegistry::getAbsolutePath(path);
                return file ? {"key": normalize_dir(file), "location": file} : NOTHING;
            }
            *bool tls = CachedLocationSchemes{scheme};
            if (!exists tls) {
                return;
            }
            if (scheme == "file") {
                *string file = Hl7v2SchemaRegistry::getAbsolutePath(path.substr(7));
                return file ? {"key": "file://" + file, "location": "file://" + file} : NOTHING;
            }
            auto opts;
            if (opt_str) {
                try {
                    opts = parse_to_qore_value(opt_str);
                } catch (hash<ExceptionInfo> ex) {
                    # a cancellation of the thread or an interruption of the program is no error of the options
                    if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                        rethrow;
                    }
                    # the read reports the error
                    return;
                }
                if (opts.typeCode() != NT_HASH || !opts) {
                    return;
                }
                # a relative path is that of another file when the current directory changes
                foreach string opt in (FileOptions) {
                    if (exists opts{opt} && !absolute_path(opts{opt}.toString())) {
                        return;
                    }
                }
            }
            if (!tls) {
                return {"key": path, "location": path};
            }
            if (get_global_tls_verify_mode() != TlsVerifyMode::Strict) {
                return {"key": "tolerant:" + path, "location": path};
            }
            hash<string, string> rv = {"key": "strict:" + path, "location": path};
            if (!opt_str) {
                rv.location += "{ssl_verify_cert=True}";
                return rv;
            }
            # an option without a value is not set, and cannot be given again
            if (opts.hasKey("ssl_verify_cert") && !exists opts.ssl_verify_cert) {
                return;
            }
            if (!exists opts.ssl_verify_cert) {
                splice rv.location, -opt_str.length(), 1, "{ssl_verify_cert=True,";
            }
            return rv;
        }

        #! Returns the path of a file with the current directory if it is relative
        /** The path can have an option string at its end; it is not normalized, as that can give another file

            @return the absolute path, or @ref nothing if it would not be read as the path given
        */
        private:internal static *string getAbsolutePath(string path) {
            if (absolute_path(path)) {
                return path;
            }
            string dir = getcwd();
            # the option string of a location starts with its first brace
            if (!path || (path =~ /\}$/ && dir.find("{") != -1)) {
                return;
            }
            return dir + DirSep + path;
        }

        # process-wide registry getter (qore#8245)
        #! Loads a schema by version from a schema directory
        public static Hl7v2Schema loadVersion(string version, string schema_dir, bool reload = False) {
            if (!version) {
                throw "HL7V2-SCHEMA-ERROR", "HL7 v2 schema version must not be empty";
            }
            if (!schema_dir) {
                throw "HL7V2-SCHEMA-ERROR", "schema_dir must be provided when loading by version";
            }
            return loadFile(joinPath(joinPath(schema_dir, version), "schema.qv"), reload);
        }

        #! Registers a schema object in memory by version
        /** The schema is published to every %Program before it is stored (registered process-wide and frozen; see
            @ref Qore::SandboxManager::freezePublishedObjects() "SandboxManager::freezePublishedObjects()"), as
            getRegisteredSchema() returns it to every caller: restricted code cannot change, delete, copy or serialize
            it, and code that a trusted (governed) sandbox governs cannot delete it

            @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code may not register a schema process-wide (see
            DataProvider::DataProvider::checkSharedRegistrationOf())
            @throw SANDBOX-REGISTRATION-ERROR the publication of the schema was refused, also because code that a
            sandbox governs created it, which the message names with the remedy (create the schema in code that is
            not restricted), when the calling code is such code or runs for it, or the schema reaches an object that is
            not frozen (qore#8992); nothing is stored
            @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock of the schema, so that it cannot be published;
            nothing is stored

            @note every other object that the schema reaches (an object of another class that a subclass of
            Hl7v2Schema holds) must be frozen already, as every caller would share it (see
            @ref Qore::SandboxManager::checkPublishedObjects() "SandboxManager::checkPublishedObjects()"): share it
            first, or do not hold it; a schema that reaches another object is refused, and not stored (it stays
            frozen; qore#8992)
        */
        public static registerSchema(Hl7v2Schema schema) {
            # a schema that sandboxed code registered would be used by other callers (qore#6747); code that a trusted
            # (governed) sandbox governs registers only a schema with no code or provenance of a sandbox (qore#7838)
            DataProvider::checkSharedRegistrationOf("HL7 v2 schema registry", "schema", schema.version, schema);
            # a registered schema is returned to every caller: it is published (registered, and frozen) before it is
            # stored, outside of the registry's lock, so that restricted code cannot change, delete, copy or serialize
            # it; a refused publication stores nothing (issues #7683, #8245)
            try {
                Hl7v2SchemaRegistry::publish(schema);
            } catch (hash<ExceptionInfo> ex) {
                # code that sandboxed code calls may get here, and a schema that it created records the sandbox, which
                # refuses its publication: the refusal names the cause and the remedy (qore#8245), by the same rule as
                # loadFile()
                if (ex.err == "SANDBOX-REGISTRATION-ERROR" && SandboxManager::recordsCreationProvenance()) {
                    throw ex.err, sprintf("%s; the calling code is governed by a sandbox, or runs for code that is, "
                        "and a schema that such code created records its sandbox, so it cannot be registered for "
                        "every Program: create the schema in code that is not restricted", ex.desc), ex.arg;
                }
                rethrow;
            }
            AutoLock al(schema_mutex);
            schema_cache{"version:" + schema.version} = schema;
        }

        # process-wide registry getter (qore#8245)
        #! Returns a registered in-memory schema by version or NOTHING
        public static *Hl7v2Schema getRegisteredSchema(string version) {
            AutoLock al(schema_mutex);
            return schema_cache{"version:" + version};
        }

        #! Publishes a schema that the registry keeps for every caller before it is stored (qore#8245)
        /** Registers the schema process-wide and freezes it with
            @ref Qore::SandboxManager::freezePublishedObjects() "SandboxManager::freezePublishedObjects()", with the
            admission of the calling code.  A publication by code that a trusted (governed) sandbox governs freezes
            only what its own sandbox created detached, so a schema of the host that such code registers is only
            registered by it; it is then marked as shared as well, as before (issue #7683), so that restricted code
            that gets it from the registry cannot change its data

            @throw SANDBOX-REGISTRATION-ERROR the publication was refused, or the schema reaches an object that is not
            frozen (qore#8992)
            @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock of the schema
        */
        private:internal static publish(Hl7v2Schema schema) {
            SandboxManager::freezePublishedObjects(schema, ("Hl7v2Util::Hl7v2Schema",));
            if (!SandboxManager::isSharedObject(schema) && SandboxManager::createsSharedObjects()) {
                # the registry froze the schema before it is checked: its class vouches for no member (qore#8992)
                SandboxManager::shareObject(schema, False);
            }
            if (SandboxManager::isSharedObject(schema)) {
                # every object that the schema holds must be frozen already: every caller would share it; a schema
                # that holds another object is refused, and not stored (qore#8992)
                SandboxManager::checkPublishedObjects(schema);
            }
        }

        private static string joinPath(string base, string leaf) {
            if (!base) {
                return leaf;
            }
            return base.substr(-1) == DirSep ? base + leaf : base + DirSep + leaf;
        }
    }

    #! Generator for HL7 v2 schema artifacts from v2+ FHIR StructureDefinition resources
    public class Hl7v2StructureDefinitionSchemaGenerator {
        private {
            const IgnoredElementNames = {
                "id": True,
                "meta": True,
                "implicitRules": True,
                "language": True,
                "text": True,
                "contained": True,
                "extension": True,
                "modifierExtension": True,
            };
        }

        #! Generates an HL7 v2 segment schema from StructureDefinition resource hashes
        /** @param resources the resources, as plain or typed hashes
            @param opts the options \c version, \c source, \c license and \c note, as a plain or a typed hash; without
            \c version, the version of the first resource that has one is used

            @return the schema with the segments that the resources define

            @throw HL7V2-SCHEMA-ERROR no version was given and no resource has one
        */
        Hl7v2Schema generateSchema(list<hash<auto>> resources, *hash<auto> opts = NOTHING) {
            # plain copies without a hashdecl, as reading a member that a typed hash does not declare raises an
            # exception (qore#10245)
            hash<auto> h += opts;
            list<hash<auto>> plain_resources = map cast<hash>($1), resources;
            string version = h.version ?? inferVersion(plain_resources);
            Hl7v2Schema schema(<Hl7v2SchemaData>{
                "version": version,
                "meta": <Hl7v2SchemaMeta>{
                    "version": version,
                    "source": h.source,
                    "generated_from": "HL7 v2+ FHIR StructureDefinition",
                    "generator": "Hl7v2StructureDefinitionSchemaGenerator",
                    "license": h.license,
                    "note": h.note,
                },
                "segments": {},
            });

            foreach hash<auto> resource in (plain_resources) {
                *hash<Hl7v2SegmentDef> segment = convertSegment(resource);
                if (segment) {
                    schema.segments{segment.tag} = segment;
                }
            }
            return schema;
        }

        private string inferVersion(list<hash<auto>> resources) {
            foreach hash<auto> resource in (resources) {
                if (resource.version) {
                    return string(resource.version);
                }
            }
            throw "HL7V2-SCHEMA-ERROR", "could not infer HL7 v2 schema version from StructureDefinitions";
        }

        private *hash<Hl7v2SegmentDef> convertSegment(hash<auto> resource) {
            if (resource.resourceType != "StructureDefinition") {
                return NOTHING;
            }

            string tag = resource.type ?? resource.name ?? resource.id ?? "";
            if (tag !~ /^[A-Z0-9]{3}$/) {
                return NOTHING;
            }
            if (!isSegmentResource(resource, tag)) {
                return NOTHING;
            }

            list<hash<Hl7v2FieldDef>> fields = ();
            int position = 0;
            foreach hash<auto> element in (getElements(resource)) {
                *hash<Hl7v2FieldDef> field = convertFieldElement(tag, element, ++position);
                if (!field) {
                    --position;
                    continue;
                }
                push fields, field;
            }
            if (!fields) {
                return NOTHING;
            }

            return <Hl7v2SegmentDef>{
                "tag": tag,
                "name": stripMarkdown(resource.description ?? resource.title ?? tag),
                "fields": fields,
                "desc": resource.description ? stripMarkdown(resource.description) : NOTHING,
            };
        }

        private bool isSegmentResource(hash<auto> resource, string tag) {
            if (resource.title && string(resource.title) =~ /\(Segment\)/) {
                return True;
            }
            if (resource.text.div && string(resource.text.div) =~ /Segment:/) {
                return True;
            }
            return resource.kind == "logical" && resource.type == tag && resource.derivation == "specialization";
        }

        private list<hash<auto>> getElements(hash<auto> resource) {
            auto element_list = resource.differential.element ?? resource.snapshot.element;
            list<hash<auto>> rv = ();
            if (!element_list) {
                return rv;
            }
            foreach auto element in (element_list) {
                hash<auto> e = cast<hash>(element);
                if (isFieldElement(resource.type, e)) {
                    push rv, e;
                }
            }
            return rv;
        }

        private bool isFieldElement(string tag, hash<auto> element) {
            string path = element.path ?? "";
            string prefix = tag + ".";
            if (path.substr(0, prefix.length()) != prefix) {
                return False;
            }
            string name = path.substr(prefix.length());
            return !IgnoredElementNames{name};
        }

        private *hash<Hl7v2FieldDef> convertFieldElement(string tag, hash<auto> element, int position) {
            string name = stripMarkdown(element.definition ?? element.short ?? element.path);
            if (!name) {
                name = element.path;
            }

            int min = hl7v2_schema_to_int(element.min);
            string max_repetitions = element.max ? string(element.max) : "1";
            string datatype = "-";
            if (element.type && element.type.size() && element.type[0].code) {
                datatype = trim(string(element.type[0].code));
            }

            int max_length = hl7v2_schema_to_int(element.maxLength);
            return <Hl7v2FieldDef>{
                "position": position,
                "name": name,
                "datatype": datatype,
                "usage": min > 0 ? Hl7v2SchemaUsage::Required : Hl7v2SchemaUsage::Optional,
                "min": min,
                "max_repetitions": max_repetitions,
                "repeating": max_repetitions != "1",
                "max_length": max_length > 0 ? max_length : NOTHING,
                "desc": name,
            };
        }

        private string stripMarkdown(string s) {
            string out = replace(s, "**", "");
            return trim(out);
        }
    }

%ifndef NoXml
    #! Generator for HL7 v2 schema artifacts from XML Schema package files
    public class Hl7v2XmlSchemaPackageGenerator {
        private {
            const AttrKey = "^attributes^";
            const GeneratedFrom = "HL7 v2 XML schema package";
            const GeneratorName = "Hl7v2XmlSchemaPackageGenerator";
            const DefaultNote = "Generated from a local user-supplied HL7 v2 XML schema package; no HL7 source "
                "artifact is bundled with Qore.";
        }

        #! Generates a schema from all <tt>.xsd</tt> files below the given directory
        /** @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also
            when the object was lent to it (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
        */
        Hl7v2Schema generateSchemaFromDirectory(string dir, *hash<auto> opts = NOTHING) {
            check_caller_file_access(sprintf("the HL7 v2 XML schema directory %y", dir));
            string source_dir = normalize_dir(dir);
            if (!is_dir(source_dir)) {
                throw "HL7V2-SCHEMA-GEN-ERROR", sprintf("HL7 v2 XML schema directory does not exist: %y",
                    source_dir);
            }
            hash<string, string> files = collectXsdFiles(source_dir);
            if (!files) {
                throw "HL7V2-SCHEMA-GEN-ERROR", sprintf("no HL7 v2 XML schema .xsd files found in %y",
                    source_dir);
            }
            return generateSchemaFromFiles(files, makeSourceOptions(opts, source_dir));
        }

        #! Generates a schema from a hash of file names to XML schema text
        Hl7v2Schema generateSchemaFromFiles(hash<string, string> files, *hash<auto> opts = NOTHING) {
            if (!files) {
                throw "HL7V2-SCHEMA-GEN-ERROR", "no HL7 v2 XML schema files supplied";
            }
            # a plain copy without a hashdecl, as reading a member that a typed hash does not declare raises an
            # exception (qore#10245)
            hash<auto> h += opts;

            # empty hashes and not no value, as a set of schemas can have no named types (qore#10260)
            hash<string, hash<auto>> element_map = {};
            hash<string, hash<auto>> complex_types = {};
            hash<string, hash<auto>> simple_types = {};

            foreach string name in (sort(keys files)) {
                if (name !~ /\.xsd$/i) {
                    continue;
                }
                hash<auto> doc = parse_xml(files{name});
                hash<auto> schema = getSchemaNode(doc, name);
                mergeNamedNodes(\element_map, getChildren(schema, "element"), name);
                mergeNamedNodes(\complex_types, getChildren(schema, "complexType"), name);
                mergeNamedNodes(\simple_types, getChildren(schema, "simpleType"), name);
            }
            if (!element_map) {
                throw "HL7V2-SCHEMA-GEN-ERROR", "no top-level XML schema elements found in supplied files";
            }

            string version = h.version ?? inferVersion(h.source ?? "");
            hash<string, hash<Hl7v2SegmentDef>> segments;
            foreach string name in (sort(keys element_map)) {
                if (name !~ /^[A-Z0-9]{3}$/) {
                    continue;
                }
                *hash<Hl7v2SegmentDef> segment = convertSegment(element_map{name}, element_map, complex_types,
                    simple_types);
                if (segment) {
                    segments{segment.tag} = segment;
                }
            }
            if (!segments) {
                throw "HL7V2-SCHEMA-GEN-ERROR", "no HL7 v2 segment definitions found in supplied XML schemas";
            }

            return new Hl7v2Schema(<Hl7v2SchemaData>{
                "version": version,
                "meta": <Hl7v2SchemaMeta>{
                    "version": version,
                    "source": h.source,
                    "generated_from": GeneratedFrom,
                    "generator": GeneratorName,
                    "license": h.license,
                    "note": h.note ?? DefaultNote,
                },
                "segments": segments,
            });
        }

%ifndef NoZip
        #! Generates a schema from a local ZIP file containing HL7 v2 XML schema files
        /** @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also
            when the object was lent to it (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
        */
        Hl7v2Schema generateSchemaFromZip(string path, *hash<auto> opts = NOTHING) {
            check_caller_file_access(sprintf("the HL7 v2 XML schema ZIP file %y", path));
            if (!is_file(path)) {
                throw "HL7V2-SCHEMA-GEN-ERROR", sprintf("HL7 v2 XML schema ZIP file does not exist: %y", path);
            }

            hash<string, string> files;
            ZipFile zip(path, "r");
            foreach hash<ZipEntryInfo> entry in (zip.entries()) {
                if (entry.name =~ /\.xsd$/i) {
                    files{entry.name} = zip.readText(entry.name);
                }
            }
            if (!files) {
                throw "HL7V2-SCHEMA-GEN-ERROR", sprintf("no HL7 v2 XML schema .xsd entries found in %y", path);
            }
            return generateSchemaFromFiles(files, makeSourceOptions(opts, path));
        }
%endif

        private hash<auto> makeSourceOptions(*hash<auto> opts, string source) {
            # a plain copy: a typed hash of the caller may not declare "source" (qore#10245), and the values of a
            # caller's hash may all have the same type
            hash<auto!> rv = {};
            rv += opts;
            if (!rv.source) {
                rv.source = source;
            }
            return rv;
        }

        private hash<string, string> collectXsdFiles(string dir) {
            # an empty hash for a directory with no schema files, so that the caller reports that no file was found
            hash<string, string> rv = {};
            Dir d();
            d.chdir(dir);
            foreach string file in (sort(d.listFiles())) {
                if (file =~ /\.xsd$/i) {
                    string path = dir + DirSep + file;
                    rv{path} = ReadOnlyFile::readTextFile(path);
                }
            }
            foreach string subdir in (sort(d.listDirs())) {
                rv += collectXsdFiles(dir + DirSep + subdir);
            }
            return rv;
        }

        private string inferVersion(string source) {
            *list<*string> parts = regex_extract(source, "(2\\.[0-9]+(?:\\.[0-9]+)?)");
            if (parts) {
                return parts[0];
            }
            throw "HL7V2-SCHEMA-GEN-ERROR",
                "HL7 v2 schema version must be supplied when it cannot be inferred from the source path";
        }

        private hash<auto> getSchemaNode(hash<auto> doc, string source) {
            foreach string key in (keys doc) {
                if (localName(key) == "schema") {
                    return cast<hash>(doc{key});
                }
            }
            throw "HL7V2-SCHEMA-GEN-ERROR", sprintf("XML schema root element not found in %y", source);
        }

        private mergeNamedNodes(reference<hash<string, hash<auto>>> target, list<hash<auto>> nodes, string source) {
            foreach hash<auto> node in (nodes) {
                string name = getAttr(node, "name");
                if (name) {
                    target{name} = node;
                }
            }
        }

        private *hash<Hl7v2SegmentDef> convertSegment(hash<auto> element,
                hash<string, hash<auto>> element_map, hash<string, hash<auto>> complex_types,
                hash<string, hash<auto>> simple_types) {
            string tag = getAttr(element, "name");
            *hash<auto> complex_type = getElementComplexType(element, complex_types);
            if (!complex_type) {
                return NOTHING;
            }

            list<hash<auto>> refs = getSequenceElementRefs(cast<hash>(complex_type));
            list<hash<Hl7v2FieldDef>> fields = ();
            foreach hash<auto> ref_node in (refs) {
                *hash<Hl7v2FieldDef> field = convertFieldRef(tag, ref_node, element_map, simple_types);
                if (field) {
                    push fields, field;
                }
            }
            if (!fields) {
                return NOTHING;
            }

            return <Hl7v2SegmentDef>{
                "tag": tag,
                "name": getDocumentation(element) ?? tag,
                "fields": fields,
                "desc": getDocumentation(element),
            };
        }

        private *hash<auto> getElementComplexType(hash<auto> element, hash<string, hash<auto>> complex_types) {
            auto complex_type = getChild(element, "complexType");
            if (complex_type) {
                return cast<hash>(complex_type);
            }

            string type = cleanTypeName(getAttr(element, "type"));
            if (type) {
                return complex_types{type};
            }
            return NOTHING;
        }

        private list<hash<auto>> getSequenceElementRefs(hash<auto> complex_type) {
            auto sequence = getChild(complex_type, "sequence");
            if (!sequence) {
                return ();
            }
            list<hash<auto>> rv = ();
            foreach hash<auto> element in (getChildren(cast<hash>(sequence), "element")) {
                if (getAttr(element, "ref")) {
                    push rv, element;
                }
            }
            return rv;
        }

        private *hash<Hl7v2FieldDef> convertFieldRef(string tag, hash<auto> ref_node,
                hash<string, hash<auto>> element_map, hash<string, hash<auto>> simple_types) {
            string ref = cleanTypeName(getAttr(ref_node, "ref"));
            *list<*string> parts = regex_extract(ref, "^" + tag + "\\.([0-9]+)$");
            if (!parts) {
                return NOTHING;
            }

            int position = int(parts[0]);
            string min_occurs = getAttr(ref_node, "minOccurs");
            int min = hl7v2_schema_to_int(min_occurs ? min_occurs : "1");
            string max_occurs = getAttr(ref_node, "maxOccurs");
            string max_repetitions = normalizeMaxOccurs(max_occurs ? max_occurs : "1");
            *hash<auto> field_element = element_map{ref};
            # a field element without documentation has the default name (qore#10260)
            *string name = field_element ? getDocumentation(cast<hash>(field_element)) : NOTHING;
            if (!name) {
                name = sprintf("%s-%d", tag, position);
            }
            string datatype = field_element ? getFieldType(cast<hash>(field_element), simple_types) : "-";
            int max_length = field_element ? getMaxLength(cast<hash>(field_element), simple_types) : 0;

            return <Hl7v2FieldDef>{
                "position": position,
                "name": name,
                "datatype": datatype,
                "usage": min > 0 ? Hl7v2SchemaUsage::Required : Hl7v2SchemaUsage::Optional,
                "min": min,
                "max_repetitions": max_repetitions,
                "repeating": max_repetitions != "1",
                "max_length": max_length > 0 ? max_length : NOTHING,
                "desc": name,
            };
        }

        private string getFieldType(hash<auto> element, hash<string, hash<auto>> simple_types) {
            string type = cleanTypeName(getAttr(element, "type"));
            if (type) {
                if (simple_types{type}) {
                    string base = getRestrictionBase(simple_types{type});
                    if (base) {
                        return base;
                    }
                }
                return type;
            }

            auto simple_type = getChild(element, "simpleType");
            if (simple_type) {
                string base = getRestrictionBase(cast<hash>(simple_type));
                if (base) {
                    return base;
                }
            }
            return "-";
        }

        private int getMaxLength(hash<auto> element, hash<string, hash<auto>> simple_types) {
            auto simple_type = getChild(element, "simpleType");
            if (simple_type) {
                int len = getSimpleTypeMaxLength(cast<hash>(simple_type));
                if (len > 0) {
                    return len;
                }
            }

            string type = cleanTypeName(getAttr(element, "type"));
            if (type && simple_types{type}) {
                return getSimpleTypeMaxLength(simple_types{type});
            }
            return 0;
        }

        private int getSimpleTypeMaxLength(hash<auto> simple_type) {
            auto restriction = getChild(simple_type, "restriction");
            if (!restriction) {
                return 0;
            }
            auto max_length = getChild(cast<hash>(restriction), "maxLength");
            if (!max_length) {
                return 0;
            }
            return hl7v2_schema_to_int(getAttr(cast<hash>(max_length), "value"));
        }

        private string getRestrictionBase(hash<auto> simple_type) {
            auto restriction = getChild(simple_type, "restriction");
            if (!restriction) {
                return "";
            }
            return cleanTypeName(getAttr(cast<hash>(restriction), "base"));
        }

        private string normalizeMaxOccurs(string val) {
            if (!val || val == "1") {
                return "1";
            }
            if (val == "unbounded") {
                return "*";
            }
            return string(hl7v2_schema_to_int(val));
        }

        private *string getDocumentation(hash<auto> node) {
            auto annotation = getChild(node, "annotation");
            if (!annotation) {
                return NOTHING;
            }
            auto documentation = getChild(cast<hash>(annotation), "documentation");
            if (!documentation) {
                return NOTHING;
            }
            return cleanDocumentation(documentation);
        }

        private *string cleanDocumentation(auto doc) {
            if (doc.typeCode() == NT_LIST) {
                foreach auto entry in (doc) {
                    *string value = cleanDocumentation(entry);
                    if (value) {
                        return value;
                    }
                }
                return NOTHING;
            }
            if (doc.typeCode() == NT_HASH) {
                hash h = cast<hash>(doc);
                if (h{"^value^"}) {
                    return trim(string(h{"^value^"}));
                }
                return NOTHING;
            }

            string value = trim(string(doc));
            return value ? value : NOTHING;
        }

        private auto getChild(hash<auto> node, string child_name) {
            foreach string key in (keys node) {
                if (localName(key) == child_name) {
                    return node{key};
                }
            }
            return NOTHING;
        }

        private list<hash<auto>> getChildren(hash<auto> node, string child_name) {
            list<hash<auto>> rv = ();
            foreach string key in (keys node) {
                if (localName(key) != child_name) {
                    continue;
                }
                auto val = node{key};
                if (val.typeCode() == NT_LIST) {
                    foreach auto item in (val) {
                        push rv, cast<hash>(item);
                    }
                } else {
                    push rv, cast<hash>(val);
                }
            }
            return rv;
        }

        private string getAttr(hash<auto> node, string name) {
            hash attrs = cast<hash>(node{AttrKey} ?? {});
            return attrs{name} ? string(attrs{name}) : "";
        }

        private string cleanTypeName(string name) {
            if (!name) {
                return "";
            }
            *list<*string> parts = regex_extract(name, "^(?:[^:]+:)?(.+)$");
            return parts ? parts[0] : name;
        }

        private string localName(string name) {
            *list<*string> parts = regex_extract(name, "^(?:[^:]+:)?(.+)$");
            return parts ? parts[0] : name;
        }
    }
%endif

    #! Serializes schema data as a deterministic Qore value string
    /** Strings are written in double quotes with C-style escapes: <tt>\\\\</tt> for a backslash, <tt>\\x22</tt>
        for a double quote, <tt>\\n</tt>, <tt>\\r</tt> and <tt>\\t</tt> for a newline, a carriage return and a tab,
        and <tt>\\x</tt><i>NN</i> for the other control characters; all other characters are written as they are.

        Util::parse_to_qore_value() reads a quoted string up to the next quote character and decodes no escape
        sequences, so deserialize() decodes them in the strings and hash keys that it reads.
    */
    public class Hl7v2SchemaValueSerializer {
        #! Serializes any schema-compatible value
        /** @throw HL7V2-SCHEMA-SERIALIZATION-ERROR the value is @ref nothing or has a type the schema serializer cannot represent
        */
        public static string serialize(auto val) {
            if (val === NOTHING) {
                throw "HL7V2-SCHEMA-SERIALIZATION-ERROR", "cannot serialize NOTHING value";
            }
            switch (val.typeCode()) {
                case NT_STRING:
                    return serializeString(val);
                case NT_INT:
                    return sprintf("%d", val);
                case NT_FLOAT:
                    return Util::serialize_to_string(val);
                case NT_BOOLEAN:
                    return val ? "true" : "false";
                case NT_LIST:
                    return serializeList(val);
                case NT_HASH:
                    return serializeHash(val);
            }
            throw "HL7V2-SCHEMA-SERIALIZATION-ERROR", sprintf("cannot serialize values of type %y", val.type());
        }

        #! Serializes a schema object
        public static string serializeSchema(Hl7v2Schema schema) {
            return serialize(schema.toHash());
        }

        #! Reads a value that serialize() wrote
        /** @param str the serialized value

            @return the value read, with the escape sequences in its strings and hash keys decoded

            @throw PARSE-ERROR the string cannot be parsed
        */
        public static auto deserialize(string str) {
            return decodeValue(Util::parse_to_qore_value(str));
        }

        #! Decodes the escape sequences in the strings and hash keys of a value that Util::parse_to_qore_value() read
        private static auto decodeValue(auto val) {
            switch (val.typeCode()) {
                case NT_STRING:
                    return decodeString(val);
                case NT_LIST: {
                    list<auto> out = ();
                    foreach auto item in (val) {
                        push out, decodeValue(item);
                    }
                    return auto_cast(out);
                }
                case NT_HASH: {
                    hash<auto> out = {};
                    foreach hash<auto> i in (val.pairIterator()) {
                        out{decodeString(i.key)} = decodeValue(i.value);
                    }
                    return auto_cast(out);
                }
            }
            return val;
        }

        #! Decodes the escape sequences that serializeString() writes
        /** A backslash that does not start one of them is kept as it is; a file written before the double quote was
            written as <tt>\\x22</tt> has no double quote in its strings, as Util::parse_to_qore_value() could not read
            them
        */
        private static string decodeString(string val) {
            if (val.find("\\") == -1) {
                return val;
            }
            list<string> chars = val.splitChars();
            int size = chars.size();
            string out = "";
            for (int i = 0; i < size; ++i) {
                string ch = chars[i];
                if (ch != "\\" || (i + 1) == size) {
                    out += ch;
                    continue;
                }
                switch (chars[i + 1]) {
                    case "\\": out += "\\"; ++i; break;
                    case "\"": out += "\""; ++i; break;
                    case "n": out += "\n"; ++i; break;
                    case "r": out += "\r"; ++i; break;
                    case "t": out += "\t"; ++i; break;
                    case "x": {
                        # only the ASCII characters that serializeString() writes this way
                        if ((i + 3) < size && (chars[i + 2] + chars[i + 3]) =~ /^[0-7][0-9a-fA-F]$/) {
                            out += chr(parse_hex_string(chars[i + 2] + chars[i + 3])[0]);
                            i += 3;
                        } else {
                            out += ch;
                        }
                        break;
                    }
                    default:
                        out += ch;
                        break;
                }
            }
            return out;
        }

        private static string serializeString(string val) {
            string out;
            foreach string ch in (val.splitChars()) {
                int code = ord(ch);
                if (ch == "\\") {
                    out += "\\\\";
                } else if (ch == "\"") {
                    # Util::parse_to_qore_value() ends a quoted string at the next double quote, whatever precedes it
                    out += "\\x22";
                } else if (code == 0x0a) {
                    out += "\\n";
                } else if (code == 0x0d) {
                    out += "\\r";
                } else if (code == 0x09) {
                    out += "\\t";
                } else if (code < 0x20 || code == 0x7f) {
                    out += sprintf("\\x%02x", code);
                } else {
                    out += ch;
                }
            }
            return "\"" + out + "\"";
        }

        private static string serializeList(list val) {
            if (!val) {
                return "()";
            }
            list<string> out = ();
            foreach auto item in (val) {
                push out, serialize(item);
            }
            # Util::parse_to_qore_value() reads "(x)" as x and "(x,)" as a list with one element
            return "(" + out.join(",") + (out.size() == 1 ? ",)" : ")");
        }

        private static string serializeHash(hash val) {
            if (!val) {
                return "{}";
            }
            list<string> out = ();
            foreach string key in (sort(keys val)) {
                if (val{key} !== NOTHING) {
                    push out, serializeString(key) + "=" + serialize(val{key});
                }
            }
            return "{" + out.join(",") + "}";
        }
    }
}
