# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

public namespace RedditDataProvider {

const RedditLogo = File::readTextFile(get_script_dir() + "/reddit-logo.svg");

# Keep the fields used for catalog options and the provider request type together.
hash<auto> sub field(Type t, string title, string desc, auto example) {
    return {"type": t, "display_name": title, "short_desc": desc, "desc": desc, "example_value": example};
}

const Community = {"subreddit": field(StringType, "Subreddit", "Community name without r/", "ExampleTown")};
const Query = {"q": field(StringType, "Query", "Search terms", "garden plans")};
const Page = {
    "limit": field(IntOrNothingType, "Limit", "Maximum items to request, from 1 to 100", 20),
    "after": field(StringOrNothingType, "After", "Cursor from the preceding page", "t3_abc"),
};
const Target = {"id": field(StringType, "Fullname", "One post (t3_) or comment (t1_) fullname", "t3_abc")};
const Markdown = {"text": field(StringType, "Text", "Markdown body to publish", "The garden is open.")};

# Reddit adds fields by record kind and by the caller's permissions. Describe the
# common fields and keep the rest of each data object intact.
HashDataType sub recordType(string name, hash<auto> fields) {
    HashDataType t = new HashDataType(name).addQoreFields(fields);
    t.setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    return t;
}

const Contribution = {
    "name": {"type": StringType, "desc": "Reddit fullname"},
    "author": {"type": StringOrNothingType, "desc": "Author username when available"},
    "subreddit": {"type": StringOrNothingType, "desc": "Community name"},
    "permalink": {"type": StringOrNothingType, "desc": "Path to the contribution"},
    "score": {"type": IntOrNothingType, "desc": "Reported score"},
};
const Post = recordType("RedditPost", Contribution + {
    "title": {"type": StringType, "desc": "Post title"},
    "selftext": {"type": StringOrNothingType, "desc": "Markdown body of a text post"},
    "url": {"type": StringOrNothingType, "desc": "Post destination"},
});
const Comment = recordType("RedditComment", Contribution + {
    "body": {"type": StringType, "desc": "Comment text"},
    "parent_id": {"type": StringOrNothingType, "desc": "Parent post or comment fullname"},
});
const Subreddit = recordType("RedditSubreddit", {
    "display_name": {"type": StringType, "desc": "Community name without r/"},
    "title": {"type": StringOrNothingType, "desc": "Community title"},
    "public_description": {"type": StringOrNothingType, "desc": "Public community description"},
    "subscribers": {"type": IntOrNothingType, "desc": "Reported subscriber count"},
});
const InboxItem = recordType("RedditInboxItem", {
    "name": {"type": StringType, "desc": "Inbox item fullname"},
    "subject": {"type": StringOrNothingType, "desc": "Message subject"},
    "body": {"type": StringOrNothingType, "desc": "Message or reply text"},
    "author": {"type": StringOrNothingType, "desc": "Sender username when available"},
});
const Flair = recordType("RedditFlairTemplate", {
    "id": {"type": StringType, "desc": "Template identifier"},
    "text": {"type": StringOrNothingType, "desc": "Template text"},
});

HashDataType sub listing(HashDataType item) {
    return new HashDataType(item.getName() + "Listing").addQoreFields({
        "items": {"type": new ListDataType(item), "desc": "Reddit data objects in listing order"},
        "after": {"type": StringOrNothingType, "desc": "Next page cursor, absent on the last page"},
        "before": {"type": StringOrNothingType, "desc": "Previous page cursor when available"},
    });
}

HashDataType sub lookup(HashDataType item) {
    return new HashDataType(item.getName() + "Lookup").addQoreFields({
        "found": {"type": BoolType, "desc": "False if the requested contribution is missing or deleted"},
        "record": {"type": item.getOrNothingType(), "desc": "Contribution, absent if missing or deleted"},
    });
}

const Published = new HashDataType("RedditPublished").addQoreFields({
    "name": {"type": StringType, "desc": "Fullname of the new post or comment"},
    "url": {"type": StringOrNothingType, "desc": "URL when supplied by Reddit"},
});

hash<auto> sub action(string group, string title, string desc, hash<auto> fields, HashDataType output,
        bool write = False) {
    return {"group": group, "title": title, "desc": desc, "fields": fields, "output": output, "write": write};
}

const RedditActions = {
    "list-new-posts": action("Posts", "List new posts", "Get one page of the newest posts in a subreddit.",
        Community + Page, listing(Post)),
    "search-posts": action("Posts", "Search posts", "Search Reddit posts by query and return one page.",
        Query + Page, listing(Post)),
    "get-post": action("Posts", "Get a post", "Look up a post by fullname. Missing or deleted posts return found=false.",
        {"id": field(StringType, "Post fullname", "One post fullname starting with t3_", "t3_abc")}, lookup(Post)),
    "submit-text-post": action("Posts", "Submit a text post", "Each call publishes immediately in the named "
        "subreddit. Requires submit scope.", Community + Markdown + {
            "title": field(StringType, "Title", "Post title", "Community garden"),
        }, Published, True),
    "get-comment": action("Comments", "Get a comment", "Look up a comment by fullname. Missing or deleted "
        "comments return found=false.",
        {"id": field(StringType, "Comment fullname", "One comment fullname starting with t1_", "t1_def")}, lookup(Comment)),
    "reply": action("Comments", "Reply to a post or comment", "Each call publishes a comment immediately "
        "under the named post or comment. Requires submit scope.", Target + Markdown, Published, True),
    "get-subreddit": action("Subreddits", "Get a subreddit", "Read community details by subreddit name.",
        Community, Subreddit),
    "search-subreddits": action("Subreddits", "Search subreddits", "Find communities matching search terms.",
        Query + Page, listing(Subreddit)),
    "list-inbox": action("Messages", "List inbox items", "Read one inbox page with privatemessages scope.",
        Page, listing(InboxItem)),
    "list-post-flair": action("Flair", "List post flair templates", "List post flair available to the account "
        "in the named subreddit. Requires flair scope.", Community,
        new HashDataType("RedditFlair").addQoreFields({
            "templates": {"type": new ListDataType(Flair), "desc": "Available post flair templates"},
        })),
    "approve": action("Moderation", "Approve a post or comment", "Approve one contribution, clearing its reports "
        "and restoring it if removed. Requires modposts scope and moderator rights.", Target,
        new HashDataType("RedditApproval").addQoreFields({
            "id": {"type": StringType, "desc": "Approved post or comment fullname"},
        }), True),
};
}
