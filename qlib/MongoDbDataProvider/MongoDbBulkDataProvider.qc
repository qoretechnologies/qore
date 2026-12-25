# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MongoDbBulkDataProvider class definition

/** MongoDbBulkDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

public namespace MongoDbDataProvider {
#! MongoDB bulk data provider - executes bulk write operations on a collection
public class MongoDbBulkDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "MongoDbBulkDataProvider",
            "supports_request": True,
            "supports_children": False,
            "constructor_options": NOTHING,
        };

        #! Request type
        const RequestType = new MongoDbBulkRequestDataType();

        #! Response type
        const ResponseType = new MongoDbBulkResponseDataType();

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! The MongoDB client
        MongoClient client;

        #! The database
        MongoDatabase db;

        #! The collection
        MongoCollection coll;
    }

    #! Creates the object
    constructor(MongoClient client, MongoDatabase db, MongoCollection coll) {
        self.client = client;
        self.db = db;
        self.coll = coll;
    }

    #! Returns the data provider name
    string getName() {
        return "bulk";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "MongoDB bulk data provider - executes bulk write operations on a collection";
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Makes a request and returns the response
    /** @param req the request hash
        @param request_options the request options

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        if (!req.operations) {
            throw "MONGODB-BULK-ERROR", "operations list is required";
        }

        # Validate all operations before executing the first one so a bad filter never leaves partial writes
        list<hash<auto>> validated_ops = ();
        int idx = 0;
        foreach auto raw_op in (req.operations) {
            if (raw_op.typeCode() != NT_HASH) {
                throw "MONGODB-BULK-ERROR", sprintf("bulk operation #%d must be a hash; got type %y", idx,
                    raw_op.fullType());
            }
            hash<auto> op = raw_op;
            if (op.insertOne) {
                push validated_ops, {"kind": "insertOne", "spec": op.insertOne};
            } else if (op.updateOne) {
                hash<auto> f = validate_mongo_mutation_filter(op.updateOne.filter, False,
                    op.updateOne.match_all, sprintf("bulk operation #%d (updateOne)", idx),
                    "MONGODB-BULK-ERROR");
                push validated_ops, {"kind": "updateOne", "spec": op.updateOne, "filter": f};
            } else if (op.updateMany) {
                hash<auto> f = validate_mongo_mutation_filter(op.updateMany.filter, True,
                    op.updateMany.match_all, sprintf("bulk operation #%d (updateMany)", idx),
                    "MONGODB-BULK-ERROR");
                push validated_ops, {"kind": "updateMany", "spec": op.updateMany, "filter": f};
            } else if (op.deleteOne) {
                hash<auto> f = validate_mongo_mutation_filter(op.deleteOne.filter, False,
                    op.deleteOne.match_all, sprintf("bulk operation #%d (deleteOne)", idx),
                    "MONGODB-BULK-ERROR");
                push validated_ops, {"kind": "deleteOne", "spec": op.deleteOne, "filter": f};
            } else if (op.deleteMany) {
                hash<auto> f = validate_mongo_mutation_filter(op.deleteMany.filter, True,
                    op.deleteMany.match_all, sprintf("bulk operation #%d (deleteMany)", idx),
                    "MONGODB-BULK-ERROR");
                push validated_ops, {"kind": "deleteMany", "spec": op.deleteMany, "filter": f};
            } else if (op.replaceOne) {
                hash<auto> f = validate_mongo_mutation_filter(op.replaceOne.filter, False,
                    op.replaceOne.match_all, sprintf("bulk operation #%d (replaceOne)", idx),
                    "MONGODB-BULK-ERROR");
                push validated_ops, {"kind": "replaceOne", "spec": op.replaceOne, "filter": f};
            } else {
                throw "MONGODB-BULK-ERROR", sprintf("unknown operation type in bulk operation #%d: %y", idx, keys op);
            }
            ++idx;
        }

        int inserted_count = 0;
        int matched_count = 0;
        int modified_count = 0;
        int deleted_count = 0;
        int upserted_count = 0;
        list<auto> inserted_ids = ();
        list<auto> upserted_ids = ();

        # Process each validated operation
        foreach hash<auto> vop in (validated_ops) {
            switch (vop.kind) {
                case "insertOne": {
                    hash<auto> result = coll.insertOne(vop.spec.document);
                    ++inserted_count;
                    inserted_ids += result.insertedId;
                    break;
                }
                case "updateOne": {
                    *hash<auto> opts;
                    if (vop.spec.upsert) {
                        opts = {"upsert": True};
                    }
                    hash<auto> result = coll.updateOne(vop.filter, vop.spec.update, opts);
                    matched_count += result.matchedCount;
                    modified_count += result.modifiedCount;
                    if (result.upsertedId) {
                        ++upserted_count;
                        upserted_ids += result.upsertedId;
                    }
                    break;
                }
                case "updateMany": {
                    *hash<auto> opts;
                    if (vop.spec.upsert) {
                        opts = {"upsert": True};
                    }
                    hash<auto> result = coll.updateMany(vop.filter, vop.spec.update, opts);
                    matched_count += result.matchedCount;
                    modified_count += result.modifiedCount;
                    if (result.upsertedId) {
                        ++upserted_count;
                        upserted_ids += result.upsertedId;
                    }
                    break;
                }
                case "deleteOne": {
                    hash<auto> result = coll.deleteOne(vop.filter);
                    deleted_count += result.deletedCount;
                    break;
                }
                case "deleteMany": {
                    hash<auto> result = coll.deleteMany(vop.filter);
                    deleted_count += result.deletedCount;
                    break;
                }
                case "replaceOne": {
                    *hash<auto> opts;
                    if (vop.spec.upsert) {
                        opts = {"upsert": True};
                    }
                    hash<auto> result = coll.replaceOne(vop.filter, vop.spec.replacement, opts);
                    matched_count += result.matchedCount;
                    modified_count += result.modifiedCount;
                    if (result.upsertedId) {
                        ++upserted_count;
                        upserted_ids += result.upsertedId;
                    }
                    break;
                }
            }
        }

        return {
            "inserted_count": inserted_count,
            "matched_count": matched_count,
            "modified_count": modified_count,
            "deleted_count": deleted_count,
            "upserted_count": upserted_count,
            "inserted_ids": inserted_ids,
            "upserted_ids": upserted_ids,
        };
    }
}

#! Bulk request data type
public class MongoDbBulkRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "operations": {
                "display_name": "Operations",
                "short_desc": "List of bulk write operations",
                "type": SoftListType,
                "desc": "A list of bulk write operations. Each operation is a hash with one of the following keys:\n"
                    "- insertOne: {document: {...}}\n"
                    "- updateOne: {filter: {...}, update: {...}, upsert: bool} (non-empty filter required)\n"
                    "- updateMany: {filter: {...}, update: {...}, upsert: bool, match_all: bool} (non-empty filter "
                    "required unless match_all is True)\n"
                    "- deleteOne: {filter: {...}} (non-empty filter required)\n"
                    "- deleteMany: {filter: {...}, match_all: bool} (non-empty filter required unless match_all is "
                    "True)\n"
                    "- replaceOne: {filter: {...}, replacement: {...}, upsert: bool} (non-empty filter required)\n"
                    "All operations are validated before the first operation executes.",
                "required": True,
            },
            "ordered": {
                "display_name": "Ordered",
                "short_desc": "Execute operations in order",
                "type": SoftBoolType,
                "desc": "If `True` (default), operations execute in order and stop on first error; "
                    "if `False`, operations may execute in any order and continue on errors",
                "default_value": True,
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("MongoDbBulkRequest") {
        addQoreFields(Fields);
    }
}

#! Bulk response data type
public class MongoDbBulkResponseDataType inherits HashDataType {
    public {
        const Fields = {
            "inserted_count": {
                "display_name": "Inserted count",
                "short_desc": "Number of documents inserted",
                "type": IntType,
                "desc": "The number of documents inserted",
            },
            "matched_count": {
                "display_name": "Matched count",
                "short_desc": "Number of documents matched for update",
                "type": IntType,
                "desc": "The number of documents matched for update operations",
            },
            "modified_count": {
                "display_name": "Modified count",
                "short_desc": "Number of documents modified",
                "type": IntType,
                "desc": "The number of documents actually modified",
            },
            "deleted_count": {
                "display_name": "Deleted count",
                "short_desc": "Number of documents deleted",
                "type": IntType,
                "desc": "The number of documents deleted",
            },
            "upserted_count": {
                "display_name": "Upserted count",
                "short_desc": "Number of documents upserted",
                "type": IntType,
                "desc": "The number of documents upserted (inserted via upsert)",
            },
            "inserted_ids": {
                "display_name": "Inserted IDs",
                "short_desc": "IDs of inserted documents",
                "type": SoftListType,
                "desc": "List of _id values for inserted documents",
            },
            "upserted_ids": {
                "display_name": "Upserted IDs",
                "short_desc": "IDs of upserted documents",
                "type": SoftListType,
                "desc": "List of _id values for upserted documents",
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("MongoDbBulkResponse") {
        addQoreFields(Fields);
    }
}
}
