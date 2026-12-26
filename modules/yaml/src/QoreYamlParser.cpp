/* indent-tabs-mode: nil -*- */
/*
    yaml Qore module

    Copyright (C) 2010 - 2026 Qore Technologies, s.r.o.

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
#include "yaml-scalar-util.h"

const char* QY_PARSE_ERR = "YAML-PARSER-ERROR";
const char* QY_LIMIT_ERR = "YAML-LIMIT-ERROR";
const char* QY_OPTION_ERR = "YAML-OPTION-ERROR";

int yaml_extract_parse_limits(const QoreHashNode* opts, YamlParseLimits& limits, ExceptionSink* xsink) {
    if (!opts) {
        return 0;
    }
    QoreValue v = opts->getKeyValue("max_alias_nodes");
    if (!v.isNothing()) {
        int64 n = v.getAsBigInt();
        if (n < 0) {
            xsink->raiseException(QY_OPTION_ERR, "invalid max_alias_nodes option: " QLLD " (must be >= 0)", n);
            return -1;
        }
        limits.max_alias_nodes = static_cast<uint64_t>(n);
    }
    v = opts->getKeyValue("max_alias_bytes");
    if (!v.isNothing()) {
        int64 n = v.getAsBigInt();
        if (n < 0) {
            xsink->raiseException(QY_OPTION_ERR, "invalid max_alias_bytes option: " QLLD " (must be >= 0)", n);
            return -1;
        }
        limits.max_alias_bytes = static_cast<uint64_t>(n);
    }
    v = opts->getKeyValue("max_depth");
    if (!v.isNothing()) {
        int64 n = v.getAsBigInt();
        if (n < 0) {
            xsink->raiseException(QY_OPTION_ERR, "invalid max_depth option: " QLLD " (must be >= 0)", n);
            return -1;
        }
        limits.max_depth = static_cast<uint64_t>(n);
    }
    v = opts->getKeyValue("max_number_exponent");
    if (!v.isNothing()) {
        int64 n = v.getAsBigInt();
        if (n < 0) {
            xsink->raiseException(QY_OPTION_ERR, "invalid max_number_exponent option: " QLLD " (must be >= 0)", n);
            return -1;
        }
        limits.max_number_exponent = static_cast<uint64_t>(n);
    }
    v = opts->getKeyValue("core_schema");
    if (!v.isNothing() && v.getAsBool()) {
        limits.core_schema = true;
    }
    return 0;
}

int yaml_count_alias(const YamlParseLimits& limits, YamlAliasCounts& counts, uint64_t nodes, uint64_t bytes,
        ExceptionSink* xsink) {
    counts.nodes = yaml_sat_add(counts.nodes, nodes);
    if (limits.max_alias_nodes && counts.nodes > limits.max_alias_nodes) {
        xsink->raiseException(QY_LIMIT_ERR, "YAML value count of aliases and merged members exceeds max_alias_nodes "
            "limit of %llu", (unsigned long long)limits.max_alias_nodes);
        return -1;
    }
    counts.bytes = yaml_sat_add(counts.bytes, bytes);
    if (limits.max_alias_bytes && counts.bytes > limits.max_alias_bytes) {
        xsink->raiseException(QY_LIMIT_ERR, "YAML byte count of aliases, number text and merged members exceeds "
            "max_alias_bytes limit of %llu", (unsigned long long)limits.max_alias_bytes);
        return -1;
    }
    return 0;
}

static int yaml_depth_error(uint64_t max_depth, ExceptionSink* xsink) {
    xsink->raiseException(QY_LIMIT_ERR, "YAML nesting depth exceeds max_depth limit of %llu",
        (unsigned long long)max_depth);
    return -1;
}

int yaml_check_nesting(const YamlParseLimits& limits, const YamlNesting& nesting, ExceptionSink* xsink) {
    if (!limits.max_depth) {
        return 0;
    }
    if (nesting.depth > limits.max_depth) {
        return yaml_depth_error(limits.max_depth, xsink);
    }
    // merge keys nested in each other add nothing to the depth of the data, but each one is a level of recursion here
    uint64_t max_merge_depth = QORE_MAX(limits.max_depth, static_cast<uint64_t>(QY_DEFAULT_MAX_DEPTH));
    if (nesting.merge_depth > max_merge_depth) {
        xsink->raiseException(QY_LIMIT_ERR, "nesting of the values of YAML merge keys exceeds limit of %llu",
            (unsigned long long)max_merge_depth);
        return -1;
    }
    return 0;
}

int yaml_check_alias_depth(const YamlParseLimits& limits, const YamlNesting& nesting, const QoreValue& v,
        uint64_t sub_depth, YamlMergePos pos, ExceptionSink* xsink) {
    if (limits.max_depth && yaml_sat_add(nesting.depth, sub_depth - yaml_merge_levels(v, pos, sub_depth))
            > limits.max_depth) {
        return yaml_depth_error(limits.max_depth, xsink);
    }
    return 0;
}

// Adds the members of mh that h does not have; count = false for an alias, which is already counted
static int yaml_merge_mapping(QoreHashNode* h, const QoreHashNode* mh, bool count, const YamlParseLimits& limits,
        YamlAliasCounts& counts, unsigned& iteration, ExceptionSink* xsink) {
    ConstHashIterator hi(mh);
    while (hi.next()) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML merge expansion")) {
            return -1;
        }
        const char* key = hi.getKey();
        if (h->existsKey(key)) {
            continue;
        }
        if (count && yaml_count_alias(limits, counts, 1, strlen(key), xsink)) {
            return -1;
        }
        h->setKeyValue(key, hi.get().refSelf(), xsink);
        if (*xsink) {
            return -1;
        }
    }
    return 0;
}

int yaml_merge_members(QoreHashNode* h, const QoreListNode* merge_values, const std::vector<YamlMergeSource>& sources,
        const YamlParseLimits& limits, YamlAliasCounts& counts, ExceptionSink* xsink) {
    assert(merge_values->size() == sources.size());
    unsigned iteration = 0;
    // process in reverse order so later merge keys override earlier ones
    for (size_t mi = merge_values->size(); mi > 0; --mi) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML merge expansion")) {
            return -1;
        }
        QoreValue mv = merge_values->retrieveEntry(mi - 1);
        const YamlMergeSource& source = sources[mi - 1];
        if (mv.getType() == NT_HASH) {
            if (yaml_merge_mapping(h, mv.get<const QoreHashNode>(), !source.alias, limits, counts, iteration, xsink)) {
                return -1;
            }
        } else if (mv.getType() == NT_LIST) {
            // merge a sequence of mappings in forward order: the first in the sequence takes precedence
            const QoreListNode* ml = mv.get<const QoreListNode>();
            assert(source.alias || source.alias_items.size() == ml->size());
            for (size_t i = 0; i < ml->size(); ++i) {
                if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML merge expansion")) {
                    return -1;
                }
                QoreValue item = ml->retrieveEntry(i);
                if (item.getType() == NT_HASH && yaml_merge_mapping(h, item.get<const QoreHashNode>(),
                        !source.alias && !source.alias_items[i], limits, counts, iteration, xsink)) {
                    return -1;
                }
            }
        }
        // other merge values are silently ignored (as per YAML spec behavior)
    }
    return 0;
}

QoreValue QoreYamlParser::parse() {
    // the text could not be converted to UTF-8; the exception is raised
    if (!valid) {
        return QoreValue();
    }

    ValueHolder rv(xsink);

    if (getCheckEvent(YAML_STREAM_START_EVENT))
        return QoreValue();

    if (getEvent())
        return QoreValue();

    if (event.type == YAML_DOCUMENT_START_EVENT) {
        if (getEvent())
            return QoreValue();

        if (event.type != YAML_DOCUMENT_END_EVENT) {
            rv = parseNode();
            if (*xsink)
                return QoreValue();

            if (getCheckEvent(YAML_DOCUMENT_END_EVENT))
                return QoreValue();

            if (getEvent())
                return QoreValue();
        }
    }

    if (checkEvent(YAML_STREAM_END_EVENT))
        return QoreValue();

    return rv.release();
}

QoreValue QoreYamlParser::parseNode(bool favor_string, bool* merge_key, uint64_t* out_sub_depth, YamlMergePos pos,
        YamlMergeSource* source) {
    // parsing recurses with the nesting of the document, which is unbounded
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    bool is_merge = yaml_is_merge_key(event);
    if (merge_key) {
        *merge_key = is_merge;
    }
    const char* anchor_ptr = (const char*)event.data.scalar.anchor;
    if (!anchor_ptr && !anchor_depth && !limits.max_depth) {
        // Fast path: no anchor, not inside an anchored subtree, and no max_depth limit
        switch (event.type) {
            case YAML_SCALAR_EVENT: {
                uint64_t dummy = 0;
                return is_merge ? QoreValue(new QoreStringNode("<<")) : parseScalar(favor_string, dummy);
            }
            case YAML_SEQUENCE_START_EVENT: {
                uint64_t dummy = 0;
                return parseSeq(dummy, pos, source);
            }
            case YAML_MAPPING_START_EVENT: {
                uint64_t dummy = 0;
                return parseMap(dummy, pos);
            }
            case YAML_ALIAS_EVENT: {
                uint64_t dummy = 0;
                return parseAlias(merge_key, dummy, pos);
            }
            default:
                xsink->raiseException(QY_PARSE_ERR, "Unexpected event '%s' when parsing YAML document",
                    get_event_name(event.type));
                return QoreValue();
        }
    }

    std::string anchor;
    const bool has_anchor = anchor_ptr != nullptr;
    if (has_anchor) {
        anchor = anchor_ptr;
        ++anchor_depth;
    }
    ON_BLOCK_EXIT([this, has_anchor]() {
        if (has_anchor) {
            --anchor_depth;
        }
    });
    uint64_t start_nodes = has_anchor ? total_nodes : 0;
    uint64_t start_bytes = has_anchor ? total_bytes : 0;
    uint64_t sub_depth = 0;
    QoreValue rv;
    switch (event.type) {
        case YAML_SCALAR_EVENT: {
            uint64_t number_text_bytes = 0;
            rv = is_merge ? QoreValue(new QoreStringNode("<<")) : parseScalar(favor_string, number_text_bytes);
            if (anchor_depth && !*xsink) {
                total_nodes = yaml_sat_add(total_nodes, 1);
                total_bytes = yaml_sat_add(total_bytes, yaml_sat_add(yaml_value_bytes(rv), number_text_bytes));
            }
            break;
        }

        case YAML_SEQUENCE_START_EVENT:
            rv = parseSeq(sub_depth, pos, source);
            break;

        case YAML_MAPPING_START_EVENT:
            rv = parseMap(sub_depth, pos);
            break;

        case YAML_ALIAS_EVENT:
            rv = parseAlias(merge_key, sub_depth, pos);
            if (out_sub_depth) {
                *out_sub_depth = sub_depth;
            }
            return rv;

        default:
            xsink->raiseException(QY_PARSE_ERR, "Unexpected event '%s' when parsing YAML document",
                get_event_name(event.type));
            return QoreValue();
    }

    if (*xsink) {
        return QoreValue();
    }

    if (out_sub_depth) {
        *out_sub_depth = sub_depth;
    }

    if (has_anchor) {
        uint64_t sub_nodes = yaml_sat_diff(total_nodes, start_nodes);
        uint64_t sub_bytes = yaml_sat_diff(total_bytes, start_bytes);
        alias_map_t::iterator i = alias_map.lower_bound(anchor);
        if (i != alias_map.end() && i->first == anchor) {
            // Replace existing anchor
            i->second.value.discard(xsink);
            i->second = {rv.refSelf(), is_merge, sub_nodes, sub_bytes, sub_depth};
        } else {
            alias_map.insert(i, alias_map_t::value_type(anchor,
                AnchoredNode{rv.refSelf(), is_merge, sub_nodes, sub_bytes, sub_depth}));
        }
    }
    return rv;
}

QoreListNode* QoreYamlParser::parseSeq(uint64_t& sub_depth, YamlMergePos pos, YamlMergeSource* source) {
    const bool merge_list = pos == YamlMergePos::Value;
    assert(!merge_list || source);
    // only a list that is the value of a merge key is merged, not a list in it
    YamlNestingHelper nh(nesting, merge_list);
    if (yaml_check_nesting(limits, nesting, xsink)) {
        return nullptr;
    }
    if (anchor_depth) {
        total_nodes = yaml_sat_add(total_nodes, 1);
    }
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

        if (getEvent())
            return nullptr;

        if (event.type == YAML_SEQUENCE_END_EVENT)
            break;

        if (merge_list) {
            source->alias_items.push_back(event.type == YAML_ALIAS_EVENT);
        }
        uint64_t child_depth = 0;
        QoreValue rv = parseNode(false, nullptr, &child_depth, merge_list ? YamlMergePos::Item : YamlMergePos::None);
        if (*xsink) {
            return nullptr;
        }
        if (child_depth > max_child_depth) {
            max_child_depth = child_depth;
        }
        l->push(rv, nullptr);
    }

    sub_depth = yaml_sat_add(max_child_depth, 1);
    return l.release();
}

QoreHashNode* QoreYamlParser::parseMap(uint64_t& sub_depth, YamlMergePos pos) {
    YamlNestingHelper nh(nesting, pos != YamlMergePos::None);
    if (yaml_check_nesting(limits, nesting, xsink)) {
        return nullptr;
    }
    if (anchor_depth) {
        total_nodes = yaml_sat_add(total_nodes, 1);
    }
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

        if (getEvent())
            return nullptr;

        if (event.type == YAML_MAPPING_END_EVENT)
            break;

        bool merge_key = false;
        // get key node and convert to string
        ValueHolder key(parseNode(true, &merge_key), xsink);
        if (*xsink)
            return nullptr;

        //printd(5, "key=%p type=%s\n", *key, key->getTypeName());

        // convert to string in default encoding
        QoreStringValueHelper str(*key, QCS_DEFAULT, xsink);
        if (*xsink)
            return nullptr;

        // a key with a NUL character cannot be a hash key; the document cannot be parsed to a hash
        if (QoreHashNode::checkKey(str->c_str(), str->size(), QY_PARSE_ERR, "YAML mapping key", xsink)) {
            return nullptr;
        }

        // get value
        if (getEvent())
            return nullptr;

        YamlMergePos value_pos = YamlMergePos::None;
        YamlMergeSource* source = nullptr;
        if (merge_key) {
            value_pos = YamlMergePos::Value;
            merge_sources.emplace_back();
            source = &merge_sources.back();
            source->alias = event.type == YAML_ALIAS_EVENT;
        }
        uint64_t child_depth = 0;
        QoreValue value = parseNode(false, nullptr, &child_depth, value_pos, source);
        if (*xsink)
            return nullptr;
        // the members of a merged mapping live at the level of this mapping
        child_depth -= yaml_merge_levels(value, value_pos, child_depth);
        if (child_depth > max_child_depth) {
            max_child_depth = child_depth;
        }

        // Check for merge key
        if (merge_key) {
            // Handle merge key - collect values to merge later
            if (!merge_values) {
                merge_values = new QoreListNode(autoTypeInfo);
            }
            merge_values->push(value, xsink);
            if (*xsink)
                return nullptr;
        } else {
            h->setKeyValue(str->c_str(), value, xsink);
            if (*xsink)
                return nullptr;
        }
    }

    // Apply merge values (explicit keys already in h take precedence)
    if (merge_values && yaml_merge_members(*h, *merge_values, merge_sources, limits, alias_counts, xsink)) {
        return nullptr;
    }

    sub_depth = yaml_sat_add(max_child_depth, 1);
    return h.release();
}

QoreValue QoreYamlParser::parseAlias(bool* merge_key, uint64_t& sub_depth, YamlMergePos pos) {
    std::string anchor((const char*)event.data.alias.anchor);
    alias_map_t::iterator i = alias_map.find(anchor);
    if (i == alias_map.end()) {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, anchor.data(), anchor.size());
        xsink->raiseException(QY_PARSE_ERR, "Reference to unknown anchor %s in alias", quoted.c_str());
        return QoreValue();
    }
    if (yaml_check_alias_depth(limits, nesting, i->second.value, i->second.sub_depth, pos, xsink)
            || yaml_count_alias(limits, alias_counts, i->second.sub_nodes, i->second.sub_bytes, xsink)) {
        return QoreValue();
    }
    total_nodes = yaml_sat_add(total_nodes, i->second.sub_nodes);
    total_bytes = yaml_sat_add(total_bytes, i->second.sub_bytes);
    sub_depth = i->second.sub_depth;
    if (merge_key) {
        *merge_key = i->second.merge_key;
    }
    return i->second.value.refSelf();
}

QoreValue QoreYamlParser::parseScalar(bool favor_string, uint64_t& number_text_bytes) {
    YamlNumberText number_text;
    ValueHolder rv(yaml_parse_scalar(event, favor_string, limits, number_text, xsink), xsink);
    if (*xsink || (number_text.extra && yaml_count_alias(limits, alias_counts, 0, number_text.extra, xsink))) {
        return QoreValue();
    }
    number_text_bytes = number_text.bytes;
    return rv.release();
}
