# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KitEventsDataProvider.qc Kit events container data provider

/*  KitEventsDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KitDataProvider module
public namespace KitDataProvider {

#! Kit events data provider - parent for all polling triggers
public class KitEventsDataProvider inherits KitDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "events",
            "desc": "Kit events/triggers data provider",
            "type": "KitEventsDataProvider",
            "supports_children": True,
            "children_can_support_observers": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! The names of the options that belong to the connection; the actions of the events do not have them
        const ConnectionOptions = keys KitDataProviderBase::BaseConstructorOptions;

        #! Child provider map for triggers
        const ChildMap = {
            EVENT_SUBSCRIBER_ACTIVATE: Class::forName("KitWatchSubscriberActivateDataProvider"),
            EVENT_SUBSCRIBER_UNSUBSCRIBE: Class::forName("KitWatchSubscriberUnsubscribeDataProvider"),
            EVENT_SUBSCRIBER_BOUNCE: Class::forName("KitWatchSubscriberBounceDataProvider"),
            EVENT_SUBSCRIBER_COMPLAIN: Class::forName("KitWatchSubscriberComplainDataProvider"),
            EVENT_FORM_SUBSCRIBE: Class::forName("KitWatchFormSubscribeDataProvider"),
            EVENT_COURSE_SUBSCRIBE: Class::forName("KitWatchCourseSubscribeDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(KitRestClient::KitRestClientIo rest) : KitDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "events";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Kit events/triggers data provider for polling-based event detection";
    }

    #! Returns child provider names
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns a child provider by name
    /** The child carries the event's option declarations, and has the values of the options that are set on the
        event's action if it is created to start the event (see
        @ref DataProvider::DataProviderActionCatalog::createEventProvider()).  It is also created to list the
        events, before any value is set.
    */
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return DataProviderActionCatalog::createEventProvider(cls, rest, ConnectionOptions);
        }
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KitDataProvider
