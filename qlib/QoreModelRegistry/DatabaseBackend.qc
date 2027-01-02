# -*- mode: qore; indent-tabs-mode: nil -*-

/*  DatabaseBackend.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main QoreModelRegistry namespace
public namespace QoreModelRegistry {

#! Database-backed model registry storage backend using SqlUtil
/** Stores model artifacts and metadata in database tables via SqlUtil.
    All tables include a \c tenant_id column for multi-tenant isolation.

    Tables used:
    - \c {prefix}models — model metadata (name, algorithm, type, provider)
    - \c {prefix}versions — version records with metadata
    - \c {prefix}blobs — artifact storage (BLOB)

    The caller is responsible for ensuring the tables exist in the database.
    Use @ref DatabaseBackend::getTableDefinitions() to get the table schemas
    for creation.

    @par Example:
    @code{.py}
    AbstractDatasource ds = ...; # your datasource
    auto backend = new DatabaseBackend(ds, {"table_prefix": "ml_", "tenant_id": "acme"});
    auto reg = new ModelRegistry({"backend": backend});
    @endcode

    @note A change of the registry commits the transaction of the datasource, and a change that fails at the
    database rolls it back. Both include work of the caller on the same datasource that is not committed yet;
    use a datasource of its own for the registry if that work must stay separate.

    @since QoreModelRegistry 1.0.0
*/
public class DatabaseBackend inherits AbstractModelRegistryBackend {
    private {
        #! Datasource for database operations
        AbstractDatasource ds;

        #! Table prefix for all registry tables
        string table_prefix;

        #! Models table
        AbstractTable models_table;

        #! Versions table
        AbstractTable versions_table;

        #! Blobs table
        AbstractTable blobs_table;
    }

    #! Creates a new database backend
    /** @param ds the datasource to use for database operations
        @param options a hash with the following keys:
        - \c table_prefix (default "ml_"): prefix for all table names
        - \c tenant_id (optional): tenant identifier for multi-tenant deployments

        @throw ML-REGISTRY-ERROR if the datasource is not provided or tables don't exist
    */
    constructor(AbstractDatasource ds, *hash<auto> options)
            : AbstractModelRegistryBackend(options.tenant_id) {
        self.ds = ds;
        table_prefix = options.table_prefix ?? "ml_";

        # Get table references
        models_table = AbstractTable::getTable(ds, table_prefix + "models");
        versions_table = AbstractTable::getTable(ds, table_prefix + "versions");
        blobs_table = AbstractTable::getTable(ds, table_prefix + "blobs");
    }

    string registerVersion(string name, binary artifact,
            hash<ModelVersionInfo> metadata) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(metadata.version_id);
        map AbstractModelRegistryBackend::validateTagName($1), metadata.tags;
        AbstractModelRegistryBackend::validateFormats(metadata);
        string version_id = metadata.version_id;
        string eff_tenant = tenant_id ?? "";

        # Ensure model record exists
        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });

        if (model_row && versions_table.selectRow({
            "columns": ("versionid",),
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
                "version_id": version_id,
            },
        })) {
            throw "ML-REGISTRY-ERROR", sprintf("version '%s' of model '%s' exists already", version_id, name);
        }

        # a failed change leaves no open transaction
        on_error ds.rollback();

        int modelid;
        if (!model_row) {
            # Insert new model record
            hash<auto> model_insert = {
                "tenant_id": eff_tenant,
                "name": name,
                "algorithm": metadata.algorithm,
                "created": now_us(),
                "modified": now_us(),
            };
            models_table.insert(model_insert);
            # Re-select to get the ID
            model_row = models_table.selectRow({
                "where": {
                    "tenant_id": eff_tenant,
                    "name": name,
                },
            });
            modelid = model_row.modelid;
        } else {
            modelid = model_row.modelid;
            # Update modified timestamp
            models_table.update({"modified": now_us()}, {
                "modelid": modelid,
            });
        }

        # Insert version record
        hash<auto> version_insert = {
            "tenant_id": eff_tenant,
            "modelid": modelid,
            "version_id": version_id,
            "algorithm": metadata.algorithm,
            "format": metadata.format ?? "qml",
            "artifact_size": artifact.size(),
            "metrics": metadata.metrics ? make_json(metadata.metrics) : NOTHING,
            "tags": metadata.tags ? make_json(metadata.tags) : "[]",
            "training_data_hash": metadata.training_data_hash,
            "description": metadata.description,
            "config": metadata.config ? make_json(metadata.config) : NOTHING,
            "metadata": make_json(metadata),
            "created": now_us(),
        };
        versions_table.insert(version_insert);

        # Get the version row ID
        *hash<auto> ver_row = versions_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "modelid": modelid,
                "version_id": version_id,
            },
        });

        # Insert artifact blob
        hash<ModelArtifactInfo> artifact_info = metadata.artifacts
            ? metadata.artifacts[0]
            : <ModelArtifactInfo>{
                "name": "model",
                "role": "model",
                "format": metadata.format ?? "qml",
                "size": artifact.size(),
                "safe_to_parse": True,
                "executable": True,
            };
        blobs_table.insert({
            "tenant_id": eff_tenant,
            "versionid": ver_row.versionid,
            "artifact_name": artifact_info.name ?? "model",
            "artifact_metadata": make_json(artifact_info),
            "data": artifact,
        });

        ds.commit();
        return version_id;
    }

    binary loadArtifact(string name, string version_id) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        return loadNamedArtifact(name, version_id, "model");
    }

    nothing registerNamedArtifact(string name, string version_id, string artifact_name,
            binary artifact, hash<ModelArtifactInfo> metadata) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        AbstractModelRegistryBackend::validateArtifactName(artifact_name);
        if (exists metadata.format) {
            AbstractModelRegistryBackend::validateFormat(metadata.format);
        }
        string eff_tenant = tenant_id ?? "";
        hash<auto> ver_row = getVersionRow(name, version_id, eff_tenant);

        metadata.name = artifact_name;
        metadata.size = artifact.size();
        *hash<auto> existing = blobs_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "versionid": ver_row.versionid,
                "artifact_name": artifact_name,
            },
        });
        hash<auto> values = {
            "tenant_id": eff_tenant,
            "versionid": ver_row.versionid,
            "artifact_name": artifact_name,
            "artifact_metadata": make_json(metadata),
            "data": artifact,
        };
        # a failed change leaves no open transaction
        on_error ds.rollback();

        if (existing) {
            blobs_table.update(values, {"blobid": existing.blobid});
        } else {
            blobs_table.insert(values);
        }

        hash<ModelVersionInfo> version_meta = getVersionMetadata(name, version_id);
        list<hash<ModelArtifactInfo>> artifacts = listArtifacts(name, version_id);
        bool replaced = False;
        for (int i = 0; i < artifacts.size(); ++i) {
            if (artifacts[i].name == artifact_name) {
                artifacts[i] = metadata;
                replaced = True;
                break;
            }
        }
        if (!replaced) {
            push artifacts, metadata;
        }
        version_meta.artifacts = artifacts;
        versions_table.update({"metadata": make_json(version_meta)}, {
            "versionid": ver_row.versionid,
        });

        ds.commit();
    }

    binary loadNamedArtifact(string name, string version_id, string artifact_name) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        AbstractModelRegistryBackend::validateArtifactName(artifact_name);
        string eff_tenant = tenant_id ?? "";
        hash<auto> ver_row = getVersionRow(name, version_id, eff_tenant);

        # Load blob
        *hash<auto> blob_row = blobs_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "versionid": ver_row.versionid,
                "artifact_name": artifact_name,
            },
        });
        if (!blob_row && artifact_name == "model") {
            # Compatibility with old schemas/data that had one unnamed blob
            blob_row = blobs_table.selectRow({
                "where": {
                    "tenant_id": eff_tenant,
                    "versionid": ver_row.versionid,
                },
            });
        }
        if (!blob_row) {
            throw "ML-REGISTRY-ERROR",
                sprintf("artifact '%s' for version '%s' of model '%s' not found",
                    artifact_name, version_id, name);
        }

        return blob_row.data;
    }

    list<hash<ModelArtifactInfo>> listArtifacts(string name, string version_id) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        string eff_tenant = tenant_id ?? "";
        hash<auto> ver_row = getVersionRow(name, version_id, eff_tenant);

        *list<auto> rows = blobs_table.selectRows({
            "where": {
                "tenant_id": eff_tenant,
                "versionid": ver_row.versionid,
            },
        });
        list<hash<ModelArtifactInfo>> result();
        foreach hash<auto> row in (rows) {
            if (row.artifact_metadata) {
                push result, AbstractModelRegistryBackend::normalizeArtifactInfo(
                    parse_json(row.artifact_metadata));
            } else {
                push result, <ModelArtifactInfo>{
                    "name": row.artifact_name ?? "model",
                    "role": "model",
                    "format": "binary",
                    "size": row.data.size(),
                };
            }
        }
        return result;
    }

    list<hash<ModelVersionInfo>> listVersions(string name) {
        AbstractModelRegistryBackend::validateModelName(name);
        string eff_tenant = tenant_id ?? "";

        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (!model_row) {
            return ();
        }

        *list<auto> rows = versions_table.selectRows({
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
            },
            "orderby": "created",
        });

        list<hash<ModelVersionInfo>> result();
        foreach hash<auto> row in (rows) {
            push result, buildVersionInfo(row, name);
        }
        return result;
    }

    list<string> listModels() {
        string eff_tenant = tenant_id ?? "";

        *list<auto> rows = models_table.selectRows({
            "where": {
                "tenant_id": eff_tenant,
            },
            "orderby": "name",
        });

        list<string> result();
        foreach hash<auto> row in (rows) {
            push result, row.name;
        }
        return result;
    }

    nothing tag(string name, string version_id, string tag_name) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        AbstractModelRegistryBackend::validateTagName(tag_name);
        string eff_tenant = tenant_id ?? "";

        hash<auto> ver_info = getVersionRow(name, version_id, eff_tenant);

        # Parse existing tags, add new one if not present
        list<string> tags = ver_info.tags ? parse_json(ver_info.tags) : ();
        if (!tags.contains(tag_name)) {
            # a failed change leaves no open transaction
            on_error ds.rollback();

            push tags, tag_name;
            versions_table.update({"tags": make_json(tags)}, {
                "versionid": ver_info.versionid,
            });
            ds.commit();
        }
    }

    nothing untag(string name, string version_id, string tag_name) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        AbstractModelRegistryBackend::validateTagName(tag_name);
        string eff_tenant = tenant_id ?? "";

        hash<auto> ver_info = getVersionRow(name, version_id, eff_tenant);

        # Parse existing tags, remove the specified one
        list<string> tags = ver_info.tags ? parse_json(ver_info.tags) : ();
        list<string> new_tags();
        foreach string t in (tags) {
            if (t != tag_name) {
                push new_tags, t;
            }
        }
        # a failed change leaves no open transaction
        on_error ds.rollback();

        versions_table.update({"tags": make_json(new_tags)}, {
            "versionid": ver_info.versionid,
        });
        ds.commit();
    }

    int prune(string name, *hash<PruneOptions> options) {
        AbstractModelRegistryBackend::validateModelName(name);
        bool keep_tagged = options.keep_tagged ?? True;
        int keep_latest = options.keep_latest ?? 5;

        list<hash<ModelVersionInfo>> versions = listVersions(name);
        if (versions.size() <= keep_latest) {
            return 0;
        }

        string eff_tenant = tenant_id ?? "";
        int keep_from = versions.size() - keep_latest;

        # Collect version IDs to delete
        list<string> version_ids_to_delete();
        for (int i = 0; i < versions.size(); ++i) {
            bool keep = (i >= keep_from);
            if (!keep && keep_tagged && versions[i].tags.size() > 0) {
                keep = True;
            }
            if (!keep) {
                push version_ids_to_delete, versions[i].version_id;
            }
        }

        if (!version_ids_to_delete) {
            return 0;
        }

        # a failed change leaves no open transaction
        on_error ds.rollback();

        # Batch lookup version row IDs
        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (model_row) {
            *list<auto> ver_rows = versions_table.selectRows({
                "columns": ("versionid",),
                "where": {
                    "tenant_id": eff_tenant,
                    "modelid": model_row.modelid,
                    "version_id": op_in(version_ids_to_delete),
                },
            });
            if (ver_rows) {
                list<int> vids = map int($1.versionid), ver_rows;
                blobs_table.del({"versionid": op_in(vids)});
                versions_table.del({"versionid": op_in(vids)});
            }
        }

        ds.commit();
        return version_ids_to_delete.size();
    }

    nothing deleteModel(string name) {
        AbstractModelRegistryBackend::validateModelName(name);
        string eff_tenant = tenant_id ?? "";

        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (!model_row) {
            throw "ML-REGISTRY-ERROR", sprintf("model '%s' not found%s", name,
                tenant_id ? sprintf(" (tenant '%s')", tenant_id) : "");
        }

        # a failed change leaves no open transaction
        on_error ds.rollback();

        # Get version IDs for batch blob deletion
        *list<auto> ver_rows = versions_table.selectRows({
            "columns": ("versionid",),
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
            },
        });
        if (ver_rows) {
            list<int> vids = map int($1.versionid), ver_rows;
            blobs_table.del({"versionid": op_in(vids)});
        }

        # Delete all versions in one operation
        versions_table.del({
            "tenant_id": eff_tenant,
            "modelid": model_row.modelid,
        });

        # Delete model record
        models_table.del({"modelid": model_row.modelid});

        ds.commit();
    }

    hash<ModelVersionInfo> getVersionMetadata(string name, string version_id) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        string eff_tenant = tenant_id ?? "";

        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (!model_row) {
            throw "ML-REGISTRY-ERROR", sprintf("model '%s' not found%s", name,
                tenant_id ? sprintf(" (tenant '%s')", tenant_id) : "");
        }

        *hash<auto> row = versions_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
                "version_id": version_id,
            },
        });
        if (!row) {
            throw "ML-REGISTRY-ERROR",
                sprintf("version '%s' not found for model '%s'", version_id, name);
        }

        return buildVersionInfo(row, name);
    }

    hash<ModelVersionInfo> getVersionManifest(string name, string version_id) {
        AbstractModelRegistryBackend::validateModelName(name);
        AbstractModelRegistryBackend::validateVersionId(version_id);
        hash<ModelVersionInfo> meta = getVersionMetadata(name, version_id);
        meta.artifacts = listArtifacts(name, version_id);
        if (!meta.execution) {
            meta.execution = <ModelExecutionInfo>{
                "runtime": meta.runtime ?? (meta.format == "qml" ? "qore-ml"
                    : (meta.format == "onnx" ? "onnxruntime" : "metadata-only")),
                "local_executable": meta.executable,
                "entry_artifact": "model",
                "requires": meta.format == "onnx" ? ("ml",) : (),
            };
        }
        return meta;
    }

    list<string> listTenants() {
        *list<auto> rows = models_table.selectRows({
            "columns": ("tenant_id",),
            "groupby": "tenant_id",
            "orderby": "tenant_id",
        });

        list<string> result();
        foreach hash<auto> row in (rows) {
            if (row.tenant_id.val()) {
                push result, row.tenant_id;
            }
        }
        return result;
    }

    nothing deleteTenantStorage(string tid) {
        AbstractModelRegistryBackend::validateTenantId(tid);

        # Get all models for this tenant
        *list<auto> model_rows = models_table.selectRows({
            "where": {"tenant_id": tid},
        });
        if (!model_rows) {
            throw "ML-REGISTRY-ERROR",
                sprintf("tenant '%s' not found in registry", tid);
        }

        # a failed change leaves no open transaction
        on_error ds.rollback();

        # Batch delete: get all version IDs for this tenant, delete blobs, versions, models
        *list<auto> ver_rows = versions_table.selectRows({
            "columns": ("versionid",),
            "where": {"tenant_id": tid},
        });
        if (ver_rows) {
            list<int> vids = map int($1.versionid), ver_rows;
            blobs_table.del({"versionid": op_in(vids)});
        }
        versions_table.del({"tenant_id": tid});
        models_table.del({"tenant_id": tid});

        ds.commit();
    }

    #! Returns table definition hashes for creating the registry schema
    /** Use these definitions to create the required tables in your database.

        @param prefix the table name prefix (default "ml_")

        @return a hash of table_name → table_definition suitable for Schema module
    */
    static hash<auto> getTableDefinitions(*string prefix) {
        if (!prefix) {
            prefix = "ml_";
        }
        return {
            (prefix + "models"): {
                "columns": {
                    "modelid": {"type": "int", "notnull": True,
                        "comment": "Model primary key"},
                    "tenant_id": {"type": "varchar", "size": 255,
                        "notnull": True, "default_value": "",
                        "comment": "Tenant identifier"},
                    "name": {"type": "varchar", "size": 255, "notnull": True,
                        "comment": "Model name"},
                    "algorithm": {"type": "varchar", "size": 255,
                        "comment": "Algorithm class name"},
                    "created": {"type": "timestamp", "notnull": True,
                        "comment": "Creation timestamp"},
                    "modified": {"type": "timestamp",
                        "comment": "Last modification timestamp"},
                },
                "primary_key": {"name": "pk_" + prefix + "models",
                    "columns": ("modelid",)},
                "indexes": {
                    ("uk_" + prefix + "models_tn"): {
                        "columns": ("tenant_id", "name"),
                        "unique": True,
                    },
                },
                "auto_triggers": {
                    "created": True,
                    "modified": True,
                    "sequence_columns": {
                        "modelid": prefix + "seq_models",
                    },
                },
            },
            (prefix + "versions"): {
                "columns": {
                    "versionid": {"type": "int", "notnull": True,
                        "comment": "Version primary key"},
                    "tenant_id": {"type": "varchar", "size": 255,
                        "notnull": True, "default_value": "",
                        "comment": "Tenant identifier"},
                    "modelid": {"type": "int", "notnull": True,
                        "comment": "FK to models table"},
                    "version_id": {"type": "varchar", "size": 255,
                        "notnull": True, "comment": "User-facing version identifier"},
                    "algorithm": {"type": "varchar", "size": 255,
                        "comment": "Algorithm class name"},
                    "format": {"type": "varchar", "size": 50,
                        "default_value": "qml", "comment": "Serialization format"},
                    "artifact_size": {"type": "int",
                        "comment": "Artifact size in bytes"},
                    "metrics": {"type": "clob",
                        "comment": "Performance metrics JSON"},
                    "tags": {"type": "clob", "default_value": "[]",
                        "comment": "Tags JSON array"},
                    "training_data_hash": {"type": "varchar", "size": 255,
                        "comment": "Training data identifier"},
                    "description": {"type": "clob",
                        "comment": "Version description"},
                    "config": {"type": "clob",
                        "comment": "Version configuration JSON (e.g., tokenizer config)"},
                    "metadata": {"type": "clob",
                        "comment": "Full ModelVersionInfo metadata JSON"},
                    "created": {"type": "timestamp", "notnull": True,
                        "comment": "Creation timestamp"},
                },
                "primary_key": {"name": "pk_" + prefix + "versions",
                    "columns": ("versionid",)},
                "indexes": {
                    ("uk_" + prefix + "versions_tmv"): {
                        "columns": ("tenant_id", "modelid", "version_id"),
                        "unique": True,
                    },
                },
                "foreign_constraints": {
                    ("fk_" + prefix + "versions_model"): {
                        "columns": ("modelid",),
                        "table": prefix + "models",
                        "target_columns": ("modelid",),
                    },
                },
                "auto_triggers": {
                    "sequence_columns": {
                        "versionid": prefix + "seq_versions",
                    },
                },
            },
            (prefix + "blobs"): {
                "columns": {
                    "blobid": {"type": "int", "notnull": True,
                        "comment": "Blob primary key"},
                    "tenant_id": {"type": "varchar", "size": 255,
                        "notnull": True, "default_value": "",
                        "comment": "Tenant identifier"},
                    "versionid": {"type": "int", "notnull": True,
                        "comment": "FK to versions table"},
                    "data": {"type": "blob",
                        "comment": "Serialized model artifact; NULL for remote models"},
                    "artifact_name": {"type": "varchar", "size": 255,
                        "notnull": True, "default_value": "model",
                        "comment": "Package-local artifact name"},
                    "artifact_metadata": {"type": "clob",
                        "comment": "Named artifact metadata JSON"},
                },
                "primary_key": {"name": "pk_" + prefix + "blobs",
                    "columns": ("blobid",)},
                "indexes": {
                    ("uk_" + prefix + "blobs_tv"): {
                        "columns": ("tenant_id", "versionid", "artifact_name"),
                        "unique": True,
                    },
                },
                "foreign_constraints": {
                    ("fk_" + prefix + "blobs_version"): {
                        "columns": ("versionid",),
                        "table": prefix + "versions",
                        "target_columns": ("versionid",),
                    },
                },
                "auto_triggers": {
                    "sequence_columns": {
                        "blobid": prefix + "seq_blobs",
                    },
                },
            },
        };
    }

    #! Private: gets a version row, throwing if not found
    private hash<auto> getVersionRow(string name, string version_id, string eff_tenant) {
        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (!model_row) {
            throw "ML-REGISTRY-ERROR", sprintf("model '%s' not found%s", name,
                tenant_id ? sprintf(" (tenant '%s')", tenant_id) : "");
        }

        *hash<auto> ver_row = versions_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
                "version_id": version_id,
            },
        });
        if (!ver_row) {
            throw "ML-REGISTRY-ERROR",
                sprintf("version '%s' not found for model '%s'", version_id, name);
        }

        return ver_row;
    }

    #! Private: builds typed version metadata from a database row
    private hash<ModelVersionInfo> buildVersionInfo(hash<auto> row, string name) {
        hash<auto> meta;
        if (row.metadata) {
            meta = parse_json(row.metadata);
        } else {
            meta = {};
        }

        meta.version_id = string(row.version_id);
        meta.name = name;
        meta.algorithm = string(row.algorithm);
        meta.created = format_date("YYYY-MM-DDTHH:mm:SSZ", date(row.created));
        meta.description = row.description ? string(row.description) : NOTHING;
        meta.metrics = row.metrics ? parse_json(row.metrics) : NOTHING;
        meta.tags = row.tags ? parse_json(row.tags) : ();
        meta.file_size = int(row.artifact_size);
        meta.format = string(row.format ?? "qml");
        meta.training_data_hash = row.training_data_hash
            ? string(row.training_data_hash) : NOTHING;
        meta.tenant_id = tenant_id;
        meta.config = row.config ? parse_json(row.config) : NOTHING;
        if (!meta.framework.val()) {
            meta.framework = meta.format == "qml" ? "qore" : meta.format;
        }
        if (!meta.artifact_kind.val()) {
            meta.artifact_kind = meta.format == "qml" || meta.format == "onnx"
                ? "executable" : "metadata-only";
        }
        if (!meta.runtime.val()) {
            meta.runtime = meta.format == "qml" ? "qore-ml"
                : (meta.format == "onnx" ? "onnxruntime" : "metadata-only");
        }
        return AbstractModelRegistryBackend::normalizeVersionInfo(meta);
    }

    #! Private: deletes a single version and its blob
    private nothing deleteVersionByIdInternal(string name, string version_id,
            string eff_tenant) {
        *hash<auto> model_row = models_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "name": name,
            },
        });
        if (!model_row) {
            return;
        }

        *hash<auto> ver_row = versions_table.selectRow({
            "where": {
                "tenant_id": eff_tenant,
                "modelid": model_row.modelid,
                "version_id": version_id,
            },
        });
        if (!ver_row) {
            return;
        }

        blobs_table.del({"versionid": ver_row.versionid});
        versions_table.del({"versionid": ver_row.versionid});
    }
}

} # namespace QoreModelRegistry
