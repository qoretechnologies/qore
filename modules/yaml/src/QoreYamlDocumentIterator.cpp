/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreYamlDocumentIterator.cpp

    Qore Programming Language

    Copyright 2003 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include "yaml-module.h"
#include "QC_YamlDocumentIterator.h"
#include "yaml-scalar-util.h"

QoreYamlDocumentIterator::QoreYamlDocumentIterator(const QoreStringNode* yaml_str,
                                                   bool skip_empty, int max_docs,
                                                   const YamlParseLimits& limits,
                                                   ExceptionSink* xsink)
    : parser_initialized(false), is_valid(false), skip_empty_docs(skip_empty),
      max_documents(max_docs), doc_number(0), has_event(false), from_stream(false),
      read_handler(nullptr), limits(limits) {

    TempEncodingHelper str(yaml_str, QCS_UTF8, xsink);
    if (*xsink) return;

    yaml_data = std::string(str->c_str(), str->strlen());
    initParser(xsink);
}

QoreYamlDocumentIterator::QoreYamlDocumentIterator(QoreObject* self, QoreObject* stream,
                                                   const QoreEncoding* encoding,
                                                   bool skip_empty, int max_docs,
                                                   const YamlParseLimits& limits,
                                                   ExceptionSink* xsink)
    : parser_initialized(false), is_valid(false), skip_empty_docs(skip_empty),
      max_documents(max_docs), doc_number(0), has_event(false), from_stream(true),
      read_handler(nullptr), limits(limits) {

    // Use shared streaming read handler for true streaming input; the handler has weak references to the stream and
    // the reader, which the internal members of the iterator object reference
    read_handler.reset(new YamlStreamReadHandler(stream, encoding, self, QC_YAMLDOCUMENTITERATOR));
    initParser(xsink);
}

QoreYamlDocumentIterator::~QoreYamlDocumentIterator() {
    ExceptionSink xsink;
    current_value.discard(&xsink);
    clearAliasMap(&xsink);
    cleanupParser();
}

void QoreYamlDocumentIterator::clearAliasMap(ExceptionSink* xsink) {
    for (alias_map_t::iterator i = alias_map.begin(); i != alias_map.end(); ++i) {
        i->second.value.discard(xsink);
    }
    alias_map.clear();
    total_nodes = 0;
    total_bytes = 0;
    alias_counts = YamlAliasCounts();
    nesting = YamlNesting();
}

void QoreYamlDocumentIterator::storeAnchor(const std::string& anchor, QoreValue val, uint64_t sub_nodes,
        uint64_t sub_bytes, uint64_t sub_depth, ExceptionSink* xsink) {
    alias_map_t::iterator i = alias_map.lower_bound(anchor);
    if (i != alias_map.end() && i->first == anchor) {
        // Replace existing anchor
        i->second.value.discard(xsink);
        i->second = {val.refSelf(), sub_nodes, sub_bytes, sub_depth};
    } else {
        alias_map.insert(i, alias_map_t::value_type(anchor,
            AnchoredNode{val.refSelf(), sub_nodes, sub_bytes, sub_depth}));
    }
}

int QoreYamlDocumentIterator::initParser(ExceptionSink* xsink) {
    if (!yaml_parser_initialize(&parser)) {
        xsink->raiseException(QY_PARSE_ERR, "failed to initialize YAML parser");
        return -1;
    }

    if (read_handler) {
        // Use shared streaming read handler for stream input
        read_handler->setupParser(&parser);
    } else {
        // Use string input for string-based iterator
        yaml_parser_set_input_string(&parser, (const unsigned char*)yaml_data.c_str(), yaml_data.size());
    }

    yaml_parser_set_encoding(&parser, YAML_UTF8_ENCODING);
    parser_initialized = true;
    return 0;
}

void QoreYamlDocumentIterator::cleanupParser() {
    discardEvent();
    if (parser_initialized) {
        yaml_parser_delete(&parser);
        parser_initialized = false;
    }
}

void QoreYamlDocumentIterator::discardEvent() {
    if (has_event) {
        yaml_event_delete(&event);
        has_event = false;
    }
}

int QoreYamlDocumentIterator::getEvent(ExceptionSink* xsink) {
    discardEvent();

    if (!yaml_parser_parse(&parser, &event)) {
        // Check for stream read error
        if (read_handler && read_handler->hasError()) {
            read_handler->raiseError(xsink, QY_STREAM_ERR);
        } else {
            xsink->raiseException(QY_PARSE_ERR, "YAML parse error at line %d column %d: %s",
                (int)parser.problem_mark.line + 1, (int)parser.problem_mark.column + 1,
                parser.problem ? parser.problem : "unknown error");
        }
        return -1;
    }

    has_event = true;
    return 0;
}

bool QoreYamlDocumentIterator::next(ExceptionSink* xsink) {
    current_value.discard(xsink);
    current_value = QoreValue();
    is_valid = false;
    if (*xsink || qore_check_cancel(xsink, "YAML document iteration")) {
        return false;
    }

    // Check max documents limit
    if (max_documents > 0 && doc_number >= max_documents) {
        return false;
    }

    unsigned iteration = 0;
    while (true) {
        // Parsing a document can recursively process a large data structure.
        if (++iteration % 10 == 0) {
            if (qore_check_cancel(xsink, "YAML document iteration")) {
                return false;
            }
        }

        if (getEvent(xsink)) return false;

        switch (event.type) {
            case YAML_NO_EVENT:
            case YAML_STREAM_END_EVENT:
                // No more documents
                return false;

            case YAML_STREAM_START_EVENT:
                // Skip stream start
                continue;

            case YAML_DOCUMENT_START_EVENT: {
                // Clear alias map for new document
                clearAliasMap(xsink);

                // Parse the document
                doc_number++;
                QoreValue doc_value = parseDocument(xsink);
                if (*xsink) return false;

                // Skip empty documents if configured
                if (skip_empty_docs && doc_value.isNothing()) {
                    continue;
                }

                current_value = doc_value;
                is_valid = true;
                return true;
            }

            default:
                xsink->raiseException(QY_PARSE_ERR, "unexpected YAML event %d while looking for document",
                    (int)event.type);
                return false;
        }
    }
}

QoreValue QoreYamlDocumentIterator::getValue(ExceptionSink* xsink) {
    if (!is_valid) {
        xsink->raiseException("ITERATOR-ERROR", "iterator is not in a valid position");
        return QoreValue();
    }
    return current_value.refSelf();
}

int QoreYamlDocumentIterator::reset(ExceptionSink* xsink) {
    if (from_stream) {
        xsink->raiseException("ITERATOR-ERROR", "cannot reset stream-based iterator");
        return -1;
    }

    cleanupParser();
    current_value.discard(xsink);
    current_value = QoreValue();
    is_valid = false;
    doc_number = 0;
    return *xsink ? -1 : initParser(xsink);
}

QoreValue QoreYamlDocumentIterator::parseDocument(ExceptionSink* xsink) {
    if (getEvent(xsink)) return QoreValue();

    // Check for empty document
    if (event.type == YAML_DOCUMENT_END_EVENT) {
        return QoreValue();
    }

    QoreValue rv = parseNode(xsink);
    if (*xsink) return QoreValue();

    // Expect document end
    if (getEvent(xsink)) {
        rv.discard(xsink);
        return QoreValue();
    }

    if (event.type != YAML_DOCUMENT_END_EVENT) {
        rv.discard(xsink);
        xsink->raiseException(QY_PARSE_ERR, "expected document end event, got %d", (int)event.type);
        return QoreValue();
    }

    return rv;
}

QoreValue QoreYamlDocumentIterator::parseNode(ExceptionSink* xsink, uint64_t* out_sub_depth, YamlMergePos pos,
        YamlMergeSource* source) {
    // parsing recurses with the nesting of the document, which is unbounded
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    uint64_t start_nodes = total_nodes;
    uint64_t start_bytes = total_bytes;
    uint64_t sub_depth = 0;
    QoreValue rv;
    std::string anchor;

    switch (event.type) {
        case YAML_SCALAR_EVENT: {
            if (event.data.scalar.anchor) {
                anchor = (const char*)event.data.scalar.anchor;
            }
            uint64_t number_text_bytes = 0;
            rv = parseScalar(xsink, number_text_bytes);
            if (!*xsink) {
                total_nodes = yaml_sat_add(total_nodes, 1);
                total_bytes = yaml_sat_add(total_bytes, yaml_sat_add(yaml_value_bytes(rv), number_text_bytes));
            }
            break;
        }

        case YAML_SEQUENCE_START_EVENT:
            if (event.data.sequence_start.anchor) {
                anchor = (const char*)event.data.sequence_start.anchor;
            }
            rv = parseSequence(xsink, sub_depth, pos, source);
            break;

        case YAML_MAPPING_START_EVENT:
            if (event.data.mapping_start.anchor) {
                anchor = (const char*)event.data.mapping_start.anchor;
            }
            rv = parseMapping(xsink, sub_depth, pos);
            break;

        case YAML_ALIAS_EVENT: {
            std::string alias_anchor((const char*)event.data.alias.anchor);
            alias_map_t::iterator i = alias_map.find(alias_anchor);
            if (i == alias_map.end()) {
                QoreString quoted(QCS_UTF8);
                DateTime::formatErrorInput(quoted, alias_anchor.data(), alias_anchor.size());
                xsink->raiseException(QY_PARSE_ERR,
                    "reference to unknown anchor %s in alias", quoted.c_str());
                return QoreValue();
            }
            if (yaml_check_alias_depth(limits, nesting, i->second.value, i->second.sub_depth, pos, xsink)
                    || yaml_count_alias(limits, alias_counts, i->second.sub_nodes, i->second.sub_bytes, xsink)) {
                return QoreValue();
            }
            total_nodes = yaml_sat_add(total_nodes, i->second.sub_nodes);
            total_bytes = yaml_sat_add(total_bytes, i->second.sub_bytes);
            if (out_sub_depth) {
                *out_sub_depth = i->second.sub_depth;
            }
            return i->second.value.refSelf();
        }

        default:
            xsink->raiseException(QY_PARSE_ERR, "unexpected event type %d when parsing node",
                (int)event.type);
            return QoreValue();
    }

    if (*xsink) {
        return QoreValue();
    }

    if (out_sub_depth) {
        *out_sub_depth = sub_depth;
    }

    // Store anchor if present
    if (!anchor.empty()) {
        uint64_t sub_nodes = yaml_sat_diff(total_nodes, start_nodes);
        uint64_t sub_bytes = yaml_sat_diff(total_bytes, start_bytes);
        storeAnchor(anchor, rv, sub_nodes, sub_bytes, sub_depth, xsink);
    }

    return rv;
}

QoreListNode* QoreYamlDocumentIterator::parseSequence(ExceptionSink* xsink, uint64_t& sub_depth, YamlMergePos pos,
        YamlMergeSource* source) {
    const bool merge_list = pos == YamlMergePos::Value;
    assert(!merge_list || source);
    // only a list that is the value of a merge key is merged, not a list in it
    YamlNestingHelper nh(nesting, merge_list);
    if (yaml_check_nesting(limits, nesting, xsink)) {
        return nullptr;
    }
    total_nodes = yaml_sat_add(total_nodes, 1);
    uint64_t max_child_depth = 0;

    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);

    unsigned iteration = 0;
    while (true) {
        // Check cancellation every 10 potentially recursive parsing steps
        if (++iteration % 10 == 0) {
            if (qore_check_cancel(xsink, "YAML sequence parsing")) {
                return nullptr;
            }
        }

        if (getEvent(xsink)) return nullptr;

        if (event.type == YAML_SEQUENCE_END_EVENT) {
            break;
        }

        if (merge_list) {
            source->alias_items.push_back(event.type == YAML_ALIAS_EVENT);
        }
        uint64_t child_depth = 0;
        QoreValue val = parseNode(xsink, &child_depth, merge_list ? YamlMergePos::Item : YamlMergePos::None);
        if (*xsink) return nullptr;
        if (child_depth > max_child_depth) {
            max_child_depth = child_depth;
        }

        l->push(val, xsink);
    }

    sub_depth = yaml_sat_add(max_child_depth, 1);
    return l.release();
}

QoreHashNode* QoreYamlDocumentIterator::parseMapping(ExceptionSink* xsink, uint64_t& sub_depth, YamlMergePos pos) {
    YamlNestingHelper nh(nesting, pos != YamlMergePos::None);
    if (yaml_check_nesting(limits, nesting, xsink)) {
        return nullptr;
    }
    total_nodes = yaml_sat_add(total_nodes, 1);
    uint64_t max_child_depth = 0;

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    // Collect merge key values to apply at the end (so explicit keys take precedence)
    ReferenceHolder<QoreListNode> merge_values(xsink);
    std::vector<YamlMergeSource> merge_sources;

    unsigned iteration = 0;
    while (true) {
        // Check cancellation every 10 potentially recursive parsing steps
        if (++iteration % 10 == 0) {
            if (qore_check_cancel(xsink, "YAML mapping parsing")) {
                return nullptr;
            }
        }

        if (getEvent(xsink)) return nullptr;

        if (event.type == YAML_MAPPING_END_EVENT) {
            break;
        }

        // Parse key (must be scalar for hash key)
        if (event.type != YAML_SCALAR_EVENT) {
            xsink->raiseException(QY_PARSE_ERR, "expected scalar key in mapping, got event type %d",
                (int)event.type);
            return nullptr;
        }

        bool merge_key = yaml_is_merge_key(event);
        std::string key((const char*)event.data.scalar.value, event.data.scalar.length);
        // a key with a NUL character cannot be a hash key; the document cannot be parsed to a hash
        if (QoreHashNode::checkKey(key.c_str(), key.size(), QY_PARSE_ERR, "YAML mapping key", xsink)) {
            return nullptr;
        }
        total_nodes = yaml_sat_add(total_nodes, 1);
        total_bytes = yaml_sat_add(total_bytes, key.size());

        // Parse value
        if (getEvent(xsink)) return nullptr;

        YamlMergePos value_pos = YamlMergePos::None;
        YamlMergeSource* source = nullptr;
        if (merge_key) {
            value_pos = YamlMergePos::Value;
            merge_sources.emplace_back();
            source = &merge_sources.back();
            source->alias = event.type == YAML_ALIAS_EVENT;
        }
        uint64_t child_depth = 0;
        QoreValue val = parseNode(xsink, &child_depth, value_pos, source);
        if (*xsink) return nullptr;
        // the members of a merged mapping live at the level of this mapping
        child_depth -= yaml_merge_levels(val, value_pos, child_depth);
        if (child_depth > max_child_depth) {
            max_child_depth = child_depth;
        }

        // Check for merge key
        if (merge_key) {
            // Handle merge key - collect values to merge later
            if (!merge_values) {
                merge_values = new QoreListNode(autoTypeInfo);
            }
            merge_values->push(val, xsink);
            if (*xsink) return nullptr;
        } else {
            h->setKeyValue(key.c_str(), val, xsink);
            if (*xsink) return nullptr;
        }
    }

    // Apply merge values (explicit keys already in h take precedence)
    if (merge_values && yaml_merge_members(*h, *merge_values, merge_sources, limits, alias_counts, xsink)) {
        return nullptr;
    }

    sub_depth = yaml_sat_add(max_child_depth, 1);
    return h.release();
}

QoreValue QoreYamlDocumentIterator::parseScalar(ExceptionSink* xsink, uint64_t& number_text_bytes) {
    YamlNumberText number_text;
    ValueHolder rv(yaml_parse_scalar(event, false, limits, number_text, xsink), xsink);
    if (*xsink || (number_text.extra && yaml_count_alias(limits, alias_counts, 0, number_text.extra, xsink))) {
        return QoreValue();
    }
    number_text_bytes = number_text.bytes;
    return rv.release();
}

// Helper function to parse all documents
QoreListNode* parse_yaml_documents_intern(const QoreStringNode* yaml, const YamlParseLimits& limits,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);

    QoreYamlDocumentIterator iter(yaml, false, 0, limits, xsink);
    if (*xsink) return nullptr;

    unsigned iteration = 0;
    while (iter.next(xsink)) {
        if (++iteration % 10 == 0 && qore_check_cancel(xsink, "YAML document collection")) {
            return nullptr;
        }
        if (*xsink) return nullptr;

        QoreValue val = iter.getValue(xsink);
        if (*xsink) return nullptr;

        result->push(val, xsink);
        if (*xsink) return nullptr;
    }

    if (*xsink) return nullptr;
    return result.release();
}
