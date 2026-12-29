# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Fireworks AI action catalog

/** FireworksManifest.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace FireworksDataProvider {
#! Reviewed Fireworks operations, forms, and account-scoped dropdowns
/** The original <tt>chat-completion</tt> and <tt>create-embeddings</tt> action identities remain stable.
    Five vendor schemas retain their own API base paths. Streaming is exposed by the LLM adapter;
    app inference actions return complete responses. Dropdowns fetch one page and accept custom IDs.

    Session-token exchange, internal training-session coordination, enterprise identity administration,
    secret/key administration, developer passes, and deprecated evaluator creation are intentionally
    excluded. These are authentication/platform administration surfaces rather than model workflows.
    The generic REST action remains available for specialized requests.
*/
public class FireworksManifest {
    public {
        const hash<string, hash<RestSchemaReferenceDataInfo>> ReferenceData = {
            "accounts": <RestSchemaReferenceDataInfo>{
                "name": "accounts",
                "action": "list-accounts",
                "options": {
                    "pageSize": 200,
                },
                "records_path": (
                    "accounts",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Accounts accessible with this API key.",
            },
            "public-models": <RestSchemaReferenceDataInfo>{
                "name": "public-models",
                "action": "list-models",
                "options": {
                    "account_id": "fireworks",
                    "pageSize": 200,
                },
                "records_path": (
                    "models",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Public model catalog. Enter another model resource name if it is not on this page.",
            },
            "batch-inference-jobs": <RestSchemaReferenceDataInfo>{
                "name": "batch-inference-jobs",
                "action": "list-batch-inference-jobs",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "batchInferenceJobs",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "datasets": <RestSchemaReferenceDataInfo>{
                "name": "datasets",
                "action": "list-datasets",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "datasets",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "deployed-models": <RestSchemaReferenceDataInfo>{
                "name": "deployed-models",
                "action": "list-deployed-models",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "deployedModels",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "deployment-shapes": <RestSchemaReferenceDataInfo>{
                "name": "deployment-shapes",
                "action": "list-deployment-shapes",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "deploymentShapes",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "deployments": <RestSchemaReferenceDataInfo>{
                "name": "deployments",
                "action": "list-deployments",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "deployments",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "dpo-jobs": <RestSchemaReferenceDataInfo>{
                "name": "dpo-jobs",
                "action": "list-dpo-jobs",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "dpoJobs",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "evaluation-jobs": <RestSchemaReferenceDataInfo>{
                "name": "evaluation-jobs",
                "action": "list-evaluation-jobs",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "evaluationJobs",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "evaluations": <RestSchemaReferenceDataInfo>{
                "name": "evaluations",
                "action": "list-evaluations",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "evaluations",
                ),
                "value_field": "name",
                "display_field": "name",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "evaluators": <RestSchemaReferenceDataInfo>{
                "name": "evaluators",
                "action": "list-evaluators",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "evaluators",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "models": <RestSchemaReferenceDataInfo>{
                "name": "models",
                "action": "list-models",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "models",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "pricing-plans": <RestSchemaReferenceDataInfo>{
                "name": "pricing-plans",
                "action": "list-pricing-plans",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "pricingPlans",
                ),
                "value_field": "name",
                "display_field": "name",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "quotas": <RestSchemaReferenceDataInfo>{
                "name": "quotas",
                "action": "list-quotas",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "quotas",
                ),
                "value_field": "name",
                "display_field": "name",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "reinforcement-fine-tuning-jobs": <RestSchemaReferenceDataInfo>{
                "name": "reinforcement-fine-tuning-jobs",
                "action": "list-reinforcement-fine-tuning-jobs",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "reinforcementFineTuningJobs",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "routers": <RestSchemaReferenceDataInfo>{
                "name": "routers",
                "action": "list-routers",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "routers",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "serverless-models": <RestSchemaReferenceDataInfo>{
                "name": "serverless-models",
                "action": "list-serverless-models",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "models",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "supervised-fine-tuning-jobs": <RestSchemaReferenceDataInfo>{
                "name": "supervised-fine-tuning-jobs",
                "action": "list-supervised-fine-tuning-jobs",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "supervisedFineTuningJobs",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "training-shapes": <RestSchemaReferenceDataInfo>{
                "name": "training-shapes",
                "action": "list-training-shapes",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "trainingShapes",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "user-usage-limits": <RestSchemaReferenceDataInfo>{
                "name": "user-usage-limits",
                "action": "list-user-usage-limits",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                },
                "records_path": (
                    "userUsageLimits",
                ),
                "value_field": "name",
                "display_field": "name",
                "desc": "Resources in the selected account. Enter a resource name directly if it is not on this page.",
            },
            "inference-models": <RestSchemaReferenceDataInfo>{
                "name": "inference-models",
                "action": "list-serverless-models",
                "options": {
                    "pageSize": 200,
                },
                "options_reference": "accounts",
                "reference_option": "account_id",
                "records_path": (
                    "models",
                ),
                "value_field": "name",
                "display_field": "displayName",
                "desc": "Serverless models available to your accounts. Enter a dedicated model or router resource name directly.",
            },
            "deployment-shape-versions": <RestSchemaReferenceDataInfo>{
                "name": "deployment-shape-versions",
                "action": "list-deployment-shape-versions",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                    "deployment_shape_id": "deployment_shape_id",
                },
                "records_path": (
                    "deploymentShapeVersions",
                ),
                "value_field": "name",
                "display_field": "name",
            },
            "evaluator-versions": <RestSchemaReferenceDataInfo>{
                "name": "evaluator-versions",
                "action": "list-evaluator-versions",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                    "evaluator_id": "evaluator_id",
                },
                "records_path": (
                    "evaluatorVersions",
                ),
                "value_field": "name",
                "display_field": "name",
            },
            "training-shape-versions": <RestSchemaReferenceDataInfo>{
                "name": "training-shape-versions",
                "action": "list-training-shape-versions",
                "options": {
                    "pageSize": 200,
                },
                "options_from": {
                    "account_id": "account_id",
                    "training_shape_id": "training_shape_id",
                },
                "records_path": (
                    "trainingShapeVersions",
                ),
                "value_field": "name",
                "display_field": "name",
            },
        };

        const hash<string, hash<RestSchemaReferenceDataInfo>> ResponseReferenceData = {
            "responses": <RestSchemaReferenceDataInfo>{
                "name": "responses",
                "action": "list-responses",
                "records_path": (
                    "data",
                ),
                "value_field": "id",
                "display_field": "id",
                "desc": "Stored responses visible to this API key.",
            },
        };

        const list<hash<RestSchemaActionInfo>> ControlManifest = (
            <RestSchemaActionInfo>{
                "action": "list-accounts",
                "method": "GET",
                "path": "/v1/accounts",
                "operation_id": "Gateway_ListAccounts",
                "display_name": "List accounts",
                "short_desc": "List Accounts in Fireworks AI",
                "desc": "List Accounts. Choose the account to use in subsequent Fireworks operations. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Accounts",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-account",
                "method": "GET",
                "path": "/v1/accounts/{account_id}",
                "operation_id": "Gateway_GetAccount",
                "display_name": "Get account",
                "short_desc": "Get Account in Fireworks AI",
                "desc": "Get Account. Choose the account to use in subsequent Fireworks operations.",
                "groups": (
                    "Accounts",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-account-usage-filter-options",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/accountUsageFilterOptions",
                "operation_id": "Gateway_GetAccountUsageFilterOptions",
                "display_name": "Get account usage filter options",
                "short_desc": "Get Account Usage Filter Options in Fireworks AI",
                "desc": "Get Account Usage Filter Options. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "startTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start time",
                        "codec": "iso-8601-utc",
                    },
                    "endTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End time",
                        "codec": "iso-8601-utc",
                    },
                    "usageType": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Usage type",
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "USAGE_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "SERVERLESS",
                                "display_name": "Serverless",
                            },
                            <AllowedValueInfo>{
                                "value": "DEDICATED_DEPLOYMENT",
                                "display_name": "Dedicated deployment",
                            },
                            <AllowedValueInfo>{
                                "value": "TRAINING",
                                "display_name": "Training",
                            },
                        ),
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-audit-logs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/auditLogs",
                "operation_id": "Gateway_ListAuditLogs",
                "display_name": "List audit logs",
                "short_desc": "List Audit Logs in Fireworks AI",
                "desc": "List Audit Logs. Review account activity for operational investigations. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Audit Logs",
                ),
                "flatten_body": True,
                "fields": {
                    "startTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start time",
                        "codec": "iso-8601-utc",
                    },
                    "endTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End time",
                        "codec": "iso-8601-utc",
                    },
                    "email": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Email",
                    },
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-batch-inference-jobs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/batchInferenceJobs",
                "operation_id": "Gateway_ListBatchInferenceJobs",
                "display_name": "List batch inference jobs",
                "short_desc": "List Batch Inference Jobs in Fireworks AI",
                "desc": "List Batch Inference Jobs. Run large inference workloads asynchronously and inspect their results. **Creating jobs incurs inference charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Batch Inference",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-batch-inference-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/batchInferenceJobs",
                "operation_id": "Gateway_CreateBatchInferenceJob",
                "display_name": "Create batch inference job",
                "short_desc": "Create Batch Inference Job in Fireworks AI",
                "desc": "Create Batch Inference Job. Run large inference workloads asynchronously and inspect their results. **Creating jobs incurs inference charges.**",
                "groups": (
                    "Batch Inference",
                ),
                "flatten_body": True,
                "fields": {
                    "inferenceEndpoint": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "INFERENCE_ENDPOINT_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "CHAT_COMPLETIONS",
                                "display_name": "Chat completions",
                            },
                            <AllowedValueInfo>{
                                "value": "EMBEDDINGS",
                                "display_name": "Embeddings",
                            },
                        ),
                    },
                    "batchInferenceJobId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Batch inference job ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "precision": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PRECISION_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "FP16",
                                "display_name": "FP16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8",
                                "display_name": "FP8",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM",
                                "display_name": "FP8 MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_AR",
                                "display_name": "FP8 AR",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN",
                                "display_name": "FP8 MM KV ATTN",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_KV",
                                "display_name": "FP8 KV",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_V2",
                                "display_name": "FP8 MM V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_V2",
                                "display_name": "FP8 V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN_V2",
                                "display_name": "FP8 MM KV ATTN V2",
                            },
                            <AllowedValueInfo>{
                                "value": "NF4",
                                "display_name": "NF4",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4",
                                "display_name": "FP4",
                            },
                            <AllowedValueInfo>{
                                "value": "BF16",
                                "display_name": "BF16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_BLOCKSCALED_MM",
                                "display_name": "FP4 blockscaled MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_MX_MOE",
                                "display_name": "FP4 MX MOE",
                            },
                        ),
                    },
                    "jobProgress": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "placement": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "region": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_IOWA_1",
                                        "display_name": "US: Iowa 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_1",
                                        "display_name": "US: Virginia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_2",
                                        "display_name": "US: Virginia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_1",
                                        "display_name": "US: Illinois 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_1",
                                        "display_name": "Asia Pacific: Tokyo 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_1",
                                        "display_name": "US: Arizona 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_1",
                                        "display_name": "US: Texas 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_2",
                                        "display_name": "US: Illinois 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_FRANKFURT_1",
                                        "display_name": "Europe: Frankfurt 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_2",
                                        "display_name": "US: Texas 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_1",
                                        "display_name": "Europe: Iceland 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_2",
                                        "display_name": "Europe: Iceland 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_1",
                                        "display_name": "US: Washington 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_2",
                                        "display_name": "US: Washington 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_3",
                                        "display_name": "US: Washington 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_2",
                                        "display_name": "Asia Pacific: Tokyo 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_1",
                                        "display_name": "US: California 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_UTAH_1",
                                        "display_name": "US: Utah 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_3",
                                        "display_name": "US: Arizona 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_1",
                                        "display_name": "US: Georgia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_2",
                                        "display_name": "US: Georgia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_4",
                                        "display_name": "US: Washington 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_3",
                                        "display_name": "US: Georgia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_1",
                                        "display_name": "North America: British Columbia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_4",
                                        "display_name": "US: Georgia 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OHIO_1",
                                        "display_name": "US: Ohio 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_NEWYORK_1",
                                        "display_name": "US: New York 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_NETHERLANDS_1",
                                        "display_name": "Europe: Netherlands 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_5",
                                        "display_name": "US: Washington 5",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_MINNESOTA_1",
                                        "display_name": "US: Minnesota 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_2",
                                        "display_name": "US: California 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_2",
                                        "display_name": "North America: British Columbia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_2",
                                        "display_name": "Asia Pacific: Malaysia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OREGON_1",
                                        "display_name": "US: Oregon 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_3",
                                        "display_name": "North America: British Columbia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_NEWSOUTHWALES_1",
                                        "display_name": "Asia Pacific: New South Wales 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TAIWAN_1",
                                        "display_name": "Asia Pacific: Taiwan 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_1",
                                        "display_name": "Asia Pacific: India 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_3",
                                        "display_name": "Asia Pacific: Malaysia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_3",
                                        "display_name": "Asia Pacific: India 3",
                                    },
                                ),
                            },
                            "multiRegion": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "MULTI_REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GLOBAL",
                                        "display_name": "Global",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US",
                                        "display_name": "Us",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EUROPE",
                                        "display_name": "Europe",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "APAC",
                                        "display_name": "Apac",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CANADA",
                                        "display_name": "Canada",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NOT_US",
                                        "display_name": "Outside the US",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA",
                                        "display_name": "North America",
                                    },
                                ),
                            },
                        },
                    },
                    "lifecycle": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-batch-inference-job",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/batchInferenceJobs/{batch_inference_job_id}",
                "operation_id": "Gateway_GetBatchInferenceJob",
                "display_name": "Get batch inference job",
                "short_desc": "Get Batch Inference Job in Fireworks AI",
                "desc": "Get Batch Inference Job. Run large inference workloads asynchronously and inspect their results. **Creating jobs incurs inference charges.**",
                "groups": (
                    "Batch Inference",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "batch_inference_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Batch inference job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-batch-inference-job",
                        "ref_data": "batch-inference-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-batch-inference-job",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/batchInferenceJobs/{batch_inference_job_id}",
                "operation_id": "Gateway_DeleteBatchInferenceJob",
                "display_name": "Delete batch inference job",
                "short_desc": "Delete Batch Inference Job in Fireworks AI",
                "desc": "Delete Batch Inference Job. Run large inference workloads asynchronously and inspect their results. **Creating jobs incurs inference charges.** **Deletion is permanent.**",
                "groups": (
                    "Batch Inference",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "batch_inference_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Batch inference job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-batch-inference-job",
                        "ref_data": "batch-inference-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-billing-summary",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/billing/summary",
                "operation_id": "Gateway_GetBillingSummary",
                "display_name": "Get billing summary",
                "short_desc": "Get Billing Summary in Fireworks AI",
                "desc": "Get Billing Summary. Inspect billing information to track spending.",
                "groups": (
                    "Billing",
                ),
                "flatten_body": True,
                "fields": {
                    "startTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start time",
                        "codec": "iso-8601-utc",
                    },
                    "endTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End time",
                        "codec": "iso-8601-utc",
                    },
                    "granularity": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Granularity",
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "GRANULARITY_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "DAILY",
                                "display_name": "Daily",
                            },
                        ),
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "query-usage-costs",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/accounts/{account_id}/usageCosts:query",
                "operation_id": "Gateway_QueryUsageCosts",
                "display_name": "Query usage costs",
                "short_desc": "Query Usage Costs in Fireworks AI",
                "desc": "Query Usage Costs. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "product": <RestSchemaFieldOverlayInfo>{
                        "desc": "The product to query the usage of: serverless inference (the default), or training, with managed jobs, dedicated training and serverless training sessions.",
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PRODUCT_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "SERVERLESS_INFERENCE",
                                "display_name": "Serverless inference",
                            },
                            <AllowedValueInfo>{
                                "value": "TRAINING",
                                "display_name": "Training",
                            },
                        ),
                    },
                    "groupBy": <RestSchemaFieldOverlayInfo>{
                        "element_allowed_values": (
                            <AllowedValueInfo>{
                                "value": "HOUR",
                                "display_name": "Hour",
                            },
                            <AllowedValueInfo>{
                                "value": "DAY",
                                "display_name": "Day",
                            },
                            <AllowedValueInfo>{
                                "value": "MODEL",
                                "display_name": "Model",
                            },
                            <AllowedValueInfo>{
                                "value": "MODEL_TIER",
                                "display_name": "Model tier",
                            },
                            <AllowedValueInfo>{
                                "value": "USER",
                                "display_name": "User",
                            },
                            <AllowedValueInfo>{
                                "value": "API_KEY",
                                "display_name": "API key",
                            },
                            <AllowedValueInfo>{
                                "value": "SERVICE_TIER",
                                "display_name": "Service tier",
                            },
                            <AllowedValueInfo>{
                                "value": "JOB_ID",
                                "display_name": "Job ID",
                            },
                            <AllowedValueInfo>{
                                "value": "JOB_TYPE",
                                "display_name": "Job type",
                            },
                            <AllowedValueInfo>{
                                "value": "OFFERING",
                                "display_name": "Offering",
                            },
                            <AllowedValueInfo>{
                                "value": "TRAINING_SESSION",
                                "display_name": "Training session",
                            },
                        ),
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "startTime": <RestSchemaFieldOverlayInfo>{
                        "codec": "iso-8601-utc",
                    },
                    "endTime": <RestSchemaFieldOverlayInfo>{
                        "codec": "iso-8601-utc",
                    },
                    "scope": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "SCOPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "ACCOUNT",
                                "display_name": "Account",
                            },
                            <AllowedValueInfo>{
                                "value": "SELF",
                                "display_name": "Self",
                            },
                        ),
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "model": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "public-models",
                                "supports_custom_values": True,
                            },
                            "apiKeyId": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-billing-settings",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/billingSettings",
                "operation_id": "Gateway_GetBillingSettings",
                "display_name": "Get billing settings",
                "short_desc": "Get Billing Settings in Fireworks AI",
                "desc": "Get Billing Settings. Inspect billing information to track spending.",
                "groups": (
                    "Billing",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-account-usage",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/billingUsage",
                "operation_id": "Gateway_GetAccountUsage",
                "display_name": "Get account usage",
                "short_desc": "Get Account Usage in Fireworks AI",
                "desc": "Get Account Usage. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "startTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start time",
                        "codec": "iso-8601-utc",
                    },
                    "endTime": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End time",
                        "codec": "iso-8601-utc",
                    },
                    "usageType": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Usage type",
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "USAGE_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "SERVERLESS",
                                "display_name": "Serverless",
                            },
                            <AllowedValueInfo>{
                                "value": "DEDICATED_DEPLOYMENT",
                                "display_name": "Dedicated deployment",
                            },
                            <AllowedValueInfo>{
                                "value": "TRAINING",
                                "display_name": "Training",
                            },
                        ),
                    },
                    "timezone": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Timezone",
                    },
                    "groupBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Group by",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-datasets",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/datasets",
                "operation_id": "Gateway_ListDatasets",
                "display_name": "List datasets",
                "short_desc": "List Datasets in Fireworks AI",
                "desc": "List Datasets. Prepare and manage the data used by batch inference and fine-tuning. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-dataset",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/datasets",
                "operation_id": "Gateway_CreateDataset",
                "display_name": "Create dataset",
                "short_desc": "Create Dataset in Fireworks AI",
                "desc": "Create Dataset. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "state": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "transformed": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "originalFormat": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "FORMAT_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "CHAT",
                                                "display_name": "Chat",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "COMPLETION",
                                                "display_name": "Completion",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "RL",
                                                "display_name": "Reinforcement learning",
                                            },
                                        ),
                                    },
                                },
                            },
                            "format": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "FORMAT_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CHAT",
                                        "display_name": "Chat",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "COMPLETION",
                                        "display_name": "Completion",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "RL",
                                        "display_name": "Reinforcement learning",
                                    },
                                ),
                            },
                            "encryptionState": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-dataset",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}",
                "operation_id": "Gateway_GetDataset",
                "display_name": "Get dataset",
                "short_desc": "Get Dataset in Fireworks AI",
                "desc": "Get Dataset. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-dataset",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}",
                "operation_id": "Gateway_UpdateDataset",
                "display_name": "Update dataset",
                "short_desc": "Update Dataset in Fireworks AI",
                "desc": "Update Dataset. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "transformed": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "originalFormat": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "FORMAT_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CHAT",
                                        "display_name": "Chat",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "COMPLETION",
                                        "display_name": "Completion",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "RL",
                                        "display_name": "Reinforcement learning",
                                    },
                                ),
                            },
                        },
                    },
                    "format": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "FORMAT_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "CHAT",
                                "display_name": "Chat",
                            },
                            <AllowedValueInfo>{
                                "value": "COMPLETION",
                                "display_name": "Completion",
                            },
                            <AllowedValueInfo>{
                                "value": "RL",
                                "display_name": "Reinforcement learning",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-dataset",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}",
                "operation_id": "Gateway_DeleteDataset",
                "display_name": "Delete dataset",
                "short_desc": "Delete Dataset in Fireworks AI",
                "desc": "Delete Dataset. Prepare and manage the data used by batch inference and fine-tuning. **Deletion is permanent.**",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-dataset-download-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}:getDownloadEndpoint",
                "operation_id": "Gateway_GetDatasetDownloadEndpoint",
                "display_name": "Get dataset download endpoint",
                "short_desc": "Get Dataset Download Endpoint in Fireworks AI",
                "desc": "Get Dataset Download Endpoint. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "downloadLineage": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Download lineage",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-dataset-upload-endpoint",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}:getUploadEndpoint",
                "operation_id": "Gateway_GetDatasetUploadEndpoint",
                "display_name": "Get dataset upload endpoint",
                "short_desc": "Get Dataset Upload Endpoint in Fireworks AI",
                "desc": "Get Dataset Upload Endpoint. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "split-dataset",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}:splitDataset",
                "operation_id": "Gateway_SplitDataset",
                "display_name": "Split dataset",
                "short_desc": "Split Dataset in Fireworks AI",
                "desc": "Split Dataset. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "validate-dataset-upload",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}:validateUpload",
                "operation_id": "Gateway_ValidateDatasetUpload",
                "display_name": "Validate dataset upload",
                "short_desc": "Validate Dataset Upload in Fireworks AI",
                "desc": "Validate Dataset Upload. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-deployed-models",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployedModels",
                "operation_id": "Gateway_ListDeployedModels",
                "display_name": "List deployed models",
                "short_desc": "List Deployed Models in Fireworks AI",
                "desc": "List Deployed Models. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-deployed-model",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/deployedModels",
                "operation_id": "Gateway_CreateDeployedModel",
                "display_name": "Create deployed model",
                "short_desc": "Create Deployed Model in Fireworks AI",
                "desc": "Create Deployed Model. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "replaceMergedAddon": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Replace merged addon",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "deployment": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "deployments",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-deployed-model",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployedModels/{deployed_model_id}",
                "operation_id": "Gateway_GetDeployedModel",
                "display_name": "Get deployed model",
                "short_desc": "Get Deployed Model in Fireworks AI",
                "desc": "Get Deployed Model. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployed_model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployed model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployed-model",
                        "ref_data": "deployed-models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-deployed-model",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/deployedModels/{deployed_model_id}",
                "operation_id": "Gateway_UpdateDeployedModel",
                "display_name": "Update deployed model",
                "short_desc": "Update Deployed Model in Fireworks AI",
                "desc": "Update Deployed Model. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployed_model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployed model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployed-model",
                        "ref_data": "deployed-models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "deployment": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "deployments",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-deployed-model",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/deployedModels/{deployed_model_id}",
                "operation_id": "Gateway_DeleteDeployedModel",
                "display_name": "Delete deployed model",
                "short_desc": "Delete Deployed Model in Fireworks AI",
                "desc": "Delete Deployed Model. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** **Deletion is permanent.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployed_model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployed model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployed-model",
                        "ref_data": "deployed-models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-deployment-shapes",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deploymentShapes",
                "operation_id": "Gateway_ListDeploymentShapes",
                "display_name": "List deployment shapes",
                "short_desc": "List Deployment Shapes in Fireworks AI",
                "desc": "List Deployment Shapes. Inspect supported deployment configurations before provisioning capacity. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Deployment Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "targetModel": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Target model",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-deployment-shape",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deploymentShapes/{deployment_shape_id}",
                "operation_id": "Gateway_GetDeploymentShape",
                "display_name": "Get deployment shape",
                "short_desc": "Get Deployment Shape in Fireworks AI",
                "desc": "Get Deployment Shape. Inspect supported deployment configurations before provisioning capacity.",
                "groups": (
                    "Deployment Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "skipShapeValidation": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Skip shape validation",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment-shape",
                        "ref_data": "deployment-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-deployment-shape-versions",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deploymentShapes/{deployment_shape_id}/versions",
                "operation_id": "Gateway_ListDeploymentShapeVersions",
                "display_name": "List deployment shape versions",
                "short_desc": "List Deployment Shape Versions in Fireworks AI",
                "desc": "List Deployment Shape Versions. Inspect supported deployment configurations before provisioning capacity. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Deployment Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment-shape",
                        "ref_data": "deployment-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-deployment-shape-version",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deploymentShapes/{deployment_shape_id}/versions/{version_id}",
                "operation_id": "Gateway_GetDeploymentShapeVersion",
                "display_name": "Get deployment shape version",
                "short_desc": "Get Deployment Shape Version in Fireworks AI",
                "desc": "Get Deployment Shape Version. Inspect supported deployment configurations before provisioning capacity.",
                "groups": (
                    "Deployment Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment-shape",
                        "ref_data": "deployment-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                        "ref_data": "deployment-shape-versions",
                        "depends_on": (
                            "account_id",
                            "deployment_shape_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-deployments",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments",
                "operation_id": "Gateway_ListDeployments",
                "display_name": "List deployments",
                "short_desc": "List Deployments in Fireworks AI",
                "desc": "List Deployments. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "showDeleted": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Show deleted",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-deployment",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/deployments",
                "operation_id": "Gateway_CreateDeployment",
                "display_name": "Create deployment",
                "short_desc": "Create Deployment in Fireworks AI",
                "desc": "Create Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "hideAcceleratorCount": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hideReplicaCount": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "disableAutoDeploy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Disable auto deploy",
                    },
                    "disableSpeculativeDecoding": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Disable speculative decoding",
                    },
                    "deploymentId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                    },
                    "validateOnly": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Validate only",
                    },
                    "skipShapeValidation": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Skip shape validation",
                    },
                    "skipImageTagValidation": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Skip image tag validation",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "baseModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "acceleratorType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "ACCELERATOR_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A100_80GB",
                                "display_name": "NVIDIA A100 80GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_H100_80GB",
                                "display_name": "NVIDIA H100 80GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI300X_192GB",
                                "display_name": "AMD MI300X 192GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A10G_24GB",
                                "display_name": "NVIDIA A10G 24GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A100_40GB",
                                "display_name": "NVIDIA A100 40GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_L4_24GB",
                                "display_name": "NVIDIA L4 24GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_H200_141GB",
                                "display_name": "NVIDIA H200 141GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_B200_180GB",
                                "display_name": "NVIDIA B200 180GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI325X_256GB",
                                "display_name": "AMD MI325X 256GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI350X_288GB",
                                "display_name": "AMD MI350X 288GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_B300_288GB",
                                "display_name": "NVIDIA B300 288GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_GB200",
                                "display_name": "NVIDIA GB200",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_GB300",
                                "display_name": "NVIDIA GB300",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_VR200",
                                "display_name": "NVIDIA VR200",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI355X",
                                "display_name": "AMD MI355X",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI455X",
                                "display_name": "AMD MI455X",
                            },
                        ),
                    },
                    "precision": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PRECISION_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "FP16",
                                "display_name": "FP16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8",
                                "display_name": "FP8",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM",
                                "display_name": "FP8 MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_AR",
                                "display_name": "FP8 AR",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN",
                                "display_name": "FP8 MM KV ATTN",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_KV",
                                "display_name": "FP8 KV",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_V2",
                                "display_name": "FP8 MM V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_V2",
                                "display_name": "FP8 V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN_V2",
                                "display_name": "FP8 MM KV ATTN V2",
                            },
                            <AllowedValueInfo>{
                                "value": "NF4",
                                "display_name": "NF4",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4",
                                "display_name": "FP4",
                            },
                            <AllowedValueInfo>{
                                "value": "BF16",
                                "display_name": "BF16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_BLOCKSCALED_MM",
                                "display_name": "FP4 blockscaled MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_MX_MOE",
                                "display_name": "FP4 MX MOE",
                            },
                        ),
                    },
                    "draftModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "directRouteApiKeys": <RestSchemaFieldOverlayInfo>{
                        "sensitive": True,
                    },
                    "directRouteType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "DIRECT_ROUTE_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "INTERNET",
                                "display_name": "Internet",
                            },
                            <AllowedValueInfo>{
                                "value": "GCP_PRIVATE_SERVICE_CONNECT",
                                "display_name": "GCP Private Service Connect",
                            },
                            <AllowedValueInfo>{
                                "value": "AWS_PRIVATELINK",
                                "display_name": "AWS PrivateLink",
                            },
                        ),
                    },
                    "placement": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "region": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_IOWA_1",
                                        "display_name": "US: Iowa 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_1",
                                        "display_name": "US: Virginia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_2",
                                        "display_name": "US: Virginia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_1",
                                        "display_name": "US: Illinois 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_1",
                                        "display_name": "Asia Pacific: Tokyo 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_1",
                                        "display_name": "US: Arizona 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_1",
                                        "display_name": "US: Texas 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_2",
                                        "display_name": "US: Illinois 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_FRANKFURT_1",
                                        "display_name": "Europe: Frankfurt 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_2",
                                        "display_name": "US: Texas 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_1",
                                        "display_name": "Europe: Iceland 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_2",
                                        "display_name": "Europe: Iceland 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_1",
                                        "display_name": "US: Washington 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_2",
                                        "display_name": "US: Washington 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_3",
                                        "display_name": "US: Washington 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_2",
                                        "display_name": "Asia Pacific: Tokyo 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_1",
                                        "display_name": "US: California 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_UTAH_1",
                                        "display_name": "US: Utah 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_3",
                                        "display_name": "US: Arizona 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_1",
                                        "display_name": "US: Georgia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_2",
                                        "display_name": "US: Georgia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_4",
                                        "display_name": "US: Washington 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_3",
                                        "display_name": "US: Georgia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_1",
                                        "display_name": "North America: British Columbia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_4",
                                        "display_name": "US: Georgia 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OHIO_1",
                                        "display_name": "US: Ohio 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_NEWYORK_1",
                                        "display_name": "US: New York 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_NETHERLANDS_1",
                                        "display_name": "Europe: Netherlands 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_5",
                                        "display_name": "US: Washington 5",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_MINNESOTA_1",
                                        "display_name": "US: Minnesota 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_2",
                                        "display_name": "US: California 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_2",
                                        "display_name": "North America: British Columbia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_2",
                                        "display_name": "Asia Pacific: Malaysia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OREGON_1",
                                        "display_name": "US: Oregon 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_3",
                                        "display_name": "North America: British Columbia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_NEWSOUTHWALES_1",
                                        "display_name": "Asia Pacific: New South Wales 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TAIWAN_1",
                                        "display_name": "Asia Pacific: Taiwan 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_1",
                                        "display_name": "Asia Pacific: India 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_3",
                                        "display_name": "Asia Pacific: Malaysia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_3",
                                        "display_name": "Asia Pacific: India 3",
                                    },
                                ),
                            },
                            "multiRegion": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "MULTI_REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GLOBAL",
                                        "display_name": "Global",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US",
                                        "display_name": "Us",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EUROPE",
                                        "display_name": "Europe",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "APAC",
                                        "display_name": "Apac",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CANADA",
                                        "display_name": "Canada",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NOT_US",
                                        "display_name": "Outside the US",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA",
                                        "display_name": "North America",
                                    },
                                ),
                            },
                        },
                    },
                    "region": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hotLoadBucketType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "BUCKET_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "MINIO",
                                "display_name": "Minio",
                            },
                            <AllowedValueInfo>{
                                "value": "S3",
                                "display_name": "S3",
                            },
                            <AllowedValueInfo>{
                                "value": "NEBIUS",
                                "display_name": "Nebius",
                            },
                            <AllowedValueInfo>{
                                "value": "FW_HOSTED",
                                "display_name": "Fireworks hosted",
                            },
                        ),
                    },
                    "deploymentShape": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "deployment-shapes",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "replicaStats": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hotLoadTransitionType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "HOT_LOAD_TRANSITION_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "ASYNC",
                                "display_name": "Asynchronous",
                            },
                            <AllowedValueInfo>{
                                "value": "SYNC",
                                "display_name": "Synchronous",
                            },
                        ),
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-deployment",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}",
                "operation_id": "Gateway_GetDeployment",
                "display_name": "Get deployment",
                "short_desc": "Get Deployment in Fireworks AI",
                "desc": "Get Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-deployment",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}",
                "operation_id": "Gateway_UpdateDeployment",
                "display_name": "Update deployment",
                "short_desc": "Update Deployment in Fireworks AI",
                "desc": "Update Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "hideAcceleratorCount": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hideReplicaCount": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "skipShapeValidation": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Skip shape validation",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "baseModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "acceleratorType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "ACCELERATOR_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A100_80GB",
                                "display_name": "NVIDIA A100 80GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_H100_80GB",
                                "display_name": "NVIDIA H100 80GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI300X_192GB",
                                "display_name": "AMD MI300X 192GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A10G_24GB",
                                "display_name": "NVIDIA A10G 24GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_A100_40GB",
                                "display_name": "NVIDIA A100 40GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_L4_24GB",
                                "display_name": "NVIDIA L4 24GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_H200_141GB",
                                "display_name": "NVIDIA H200 141GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_B200_180GB",
                                "display_name": "NVIDIA B200 180GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI325X_256GB",
                                "display_name": "AMD MI325X 256GB",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI350X_288GB",
                                "display_name": "AMD MI350X 288GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_B300_288GB",
                                "display_name": "NVIDIA B300 288GB",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_GB200",
                                "display_name": "NVIDIA GB200",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_GB300",
                                "display_name": "NVIDIA GB300",
                            },
                            <AllowedValueInfo>{
                                "value": "NVIDIA_VR200",
                                "display_name": "NVIDIA VR200",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI355X",
                                "display_name": "AMD MI355X",
                            },
                            <AllowedValueInfo>{
                                "value": "AMD_MI455X",
                                "display_name": "AMD MI455X",
                            },
                        ),
                    },
                    "precision": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PRECISION_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "FP16",
                                "display_name": "FP16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8",
                                "display_name": "FP8",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM",
                                "display_name": "FP8 MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_AR",
                                "display_name": "FP8 AR",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN",
                                "display_name": "FP8 MM KV ATTN",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_KV",
                                "display_name": "FP8 KV",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_V2",
                                "display_name": "FP8 MM V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_V2",
                                "display_name": "FP8 V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN_V2",
                                "display_name": "FP8 MM KV ATTN V2",
                            },
                            <AllowedValueInfo>{
                                "value": "NF4",
                                "display_name": "NF4",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4",
                                "display_name": "FP4",
                            },
                            <AllowedValueInfo>{
                                "value": "BF16",
                                "display_name": "BF16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_BLOCKSCALED_MM",
                                "display_name": "FP4 blockscaled MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_MX_MOE",
                                "display_name": "FP4 MX MOE",
                            },
                        ),
                    },
                    "draftModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "directRouteApiKeys": <RestSchemaFieldOverlayInfo>{
                        "sensitive": True,
                    },
                    "directRouteType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "DIRECT_ROUTE_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "INTERNET",
                                "display_name": "Internet",
                            },
                            <AllowedValueInfo>{
                                "value": "GCP_PRIVATE_SERVICE_CONNECT",
                                "display_name": "GCP Private Service Connect",
                            },
                            <AllowedValueInfo>{
                                "value": "AWS_PRIVATELINK",
                                "display_name": "AWS PrivateLink",
                            },
                        ),
                    },
                    "placement": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "region": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_IOWA_1",
                                        "display_name": "US: Iowa 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_1",
                                        "display_name": "US: Virginia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_VIRGINIA_2",
                                        "display_name": "US: Virginia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_1",
                                        "display_name": "US: Illinois 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_1",
                                        "display_name": "Asia Pacific: Tokyo 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_1",
                                        "display_name": "US: Arizona 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_1",
                                        "display_name": "US: Texas 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ILLINOIS_2",
                                        "display_name": "US: Illinois 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_FRANKFURT_1",
                                        "display_name": "Europe: Frankfurt 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_TEXAS_2",
                                        "display_name": "US: Texas 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_1",
                                        "display_name": "Europe: Iceland 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_ICELAND_2",
                                        "display_name": "Europe: Iceland 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_1",
                                        "display_name": "US: Washington 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_2",
                                        "display_name": "US: Washington 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_3",
                                        "display_name": "US: Washington 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TOKYO_2",
                                        "display_name": "Asia Pacific: Tokyo 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_1",
                                        "display_name": "US: California 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_UTAH_1",
                                        "display_name": "US: Utah 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_ARIZONA_3",
                                        "display_name": "US: Arizona 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_1",
                                        "display_name": "US: Georgia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_2",
                                        "display_name": "US: Georgia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_4",
                                        "display_name": "US: Washington 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_3",
                                        "display_name": "US: Georgia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_1",
                                        "display_name": "North America: British Columbia 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_GEORGIA_4",
                                        "display_name": "US: Georgia 4",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OHIO_1",
                                        "display_name": "US: Ohio 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_NEWYORK_1",
                                        "display_name": "US: New York 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EU_NETHERLANDS_1",
                                        "display_name": "Europe: Netherlands 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_WASHINGTON_5",
                                        "display_name": "US: Washington 5",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_MINNESOTA_1",
                                        "display_name": "US: Minnesota 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_CALIFORNIA_2",
                                        "display_name": "US: California 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_2",
                                        "display_name": "North America: British Columbia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_2",
                                        "display_name": "Asia Pacific: Malaysia 2",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US_OREGON_1",
                                        "display_name": "US: Oregon 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA_BRITISHCOLUMBIA_3",
                                        "display_name": "North America: British Columbia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_NEWSOUTHWALES_1",
                                        "display_name": "Asia Pacific: New South Wales 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_TAIWAN_1",
                                        "display_name": "Asia Pacific: Taiwan 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_1",
                                        "display_name": "Asia Pacific: India 1",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_MALAYSIA_3",
                                        "display_name": "Asia Pacific: Malaysia 3",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "AP_INDIA_3",
                                        "display_name": "Asia Pacific: India 3",
                                    },
                                ),
                            },
                            "multiRegion": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "MULTI_REGION_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GLOBAL",
                                        "display_name": "Global",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "US",
                                        "display_name": "Us",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EUROPE",
                                        "display_name": "Europe",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "APAC",
                                        "display_name": "Apac",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CANADA",
                                        "display_name": "Canada",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NOT_US",
                                        "display_name": "Outside the US",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NA",
                                        "display_name": "North America",
                                    },
                                ),
                            },
                        },
                    },
                    "region": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hotLoadBucketType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "BUCKET_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "MINIO",
                                "display_name": "Minio",
                            },
                            <AllowedValueInfo>{
                                "value": "S3",
                                "display_name": "S3",
                            },
                            <AllowedValueInfo>{
                                "value": "NEBIUS",
                                "display_name": "Nebius",
                            },
                            <AllowedValueInfo>{
                                "value": "FW_HOSTED",
                                "display_name": "Fireworks hosted",
                            },
                        ),
                    },
                    "deploymentShape": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "deployment-shapes",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "replicaStats": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "hotLoadTransitionType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "HOT_LOAD_TRANSITION_TYPE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "ASYNC",
                                "display_name": "Asynchronous",
                            },
                            <AllowedValueInfo>{
                                "value": "SYNC",
                                "display_name": "Synchronous",
                            },
                        ),
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-deployment",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}",
                "operation_id": "Gateway_DeleteDeployment",
                "display_name": "Delete deployment",
                "short_desc": "Delete Deployment in Fireworks AI",
                "desc": "Delete Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** **Deletion is permanent.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "hard": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Hard",
                    },
                    "ignoreChecks": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Ignore checks",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-ledger",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}/ledger",
                "operation_id": "Gateway_GetLedger",
                "display_name": "Get ledger",
                "short_desc": "Get Ledger in Fireworks AI",
                "desc": "Get Ledger. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "reset-ledger",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}/ledger",
                "operation_id": "Gateway_ResetLedger",
                "display_name": "Reset ledger",
                "short_desc": "Reset Ledger in Fireworks AI",
                "desc": "Reset Ledger. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** **Deletion is permanent.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-deployment-shards",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}/shards",
                "operation_id": "Gateway_ListDeploymentShards",
                "display_name": "List deployment shards",
                "short_desc": "List Deployment Shards in Fireworks AI",
                "desc": "List Deployment Shards. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-termination-message",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}/terminationMessage",
                "operation_id": "Gateway_GetTerminationMessage",
                "display_name": "Get termination message",
                "short_desc": "Get Termination Message in Fireworks AI",
                "desc": "Get Termination Message. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-deployment-metrics",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}:metrics",
                "operation_id": "Gateway_GetDeploymentMetrics",
                "display_name": "Get deployment metrics",
                "short_desc": "Get Deployment Metrics in Fireworks AI",
                "desc": "Get Deployment Metrics. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "timeRange": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Time range",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "scale-deployment",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}:scale",
                "operation_id": "Gateway_ScaleDeployment",
                "display_name": "Scale deployment",
                "short_desc": "Scale Deployment in Fireworks AI",
                "desc": "Scale Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "undelete-deployment",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/deployments/{deployment_id}:undelete",
                "operation_id": "Gateway_UndeleteDeployment",
                "display_name": "Undelete deployment",
                "short_desc": "Undelete Deployment in Fireworks AI",
                "desc": "Undelete Deployment. Manage the capacity serving your models. **Creating, scaling, or restoring capacity can incur charges.**",
                "groups": (
                    "Deployments",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "deployment_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-deployment",
                        "ref_data": "deployments",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-dpo-jobs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/dpoJobs",
                "operation_id": "Gateway_ListDpoJobs",
                "display_name": "List DPO jobs",
                "short_desc": "List DPO Jobs in Fireworks AI",
                "desc": "List DPO Jobs. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "includeArchived": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Include archived",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-dpo-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/dpoJobs",
                "operation_id": "Gateway_CreateDpoJob",
                "display_name": "Create DPO job",
                "short_desc": "Create DPO Job in Fireworks AI",
                "desc": "Create DPO Job. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "evaluationDataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "thinkingTraceHistoryMode": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_INTERLEAVED",
                                "display_name": "Current turn only",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_PRESERVED",
                                "display_name": "All turns",
                            },
                        ),
                    },
                    "dpoJobId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "trainingConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "baseModel": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "public-models",
                                "supports_custom_values": True,
                            },
                        },
                    },
                    "wandbConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "apiKey": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "lossConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "method": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "METHOD_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GRPO",
                                        "display_name": "Grpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DAPO",
                                        "display_name": "Dapo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DPO",
                                        "display_name": "Dpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "ORPO",
                                        "display_name": "Orpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GSPO_TOKEN",
                                        "display_name": "GSPO token",
                                    },
                                ),
                            },
                        },
                    },
                    "awsS3Config": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobStorageConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "purpose": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PURPOSE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "PURPOSE_PILOT",
                                "display_name": "Pilot",
                            },
                        ),
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-dpo-job",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/dpoJobs/{dpo_job_id}",
                "operation_id": "Gateway_GetDpoJob",
                "display_name": "Get DPO job",
                "short_desc": "Get DPO Job in Fireworks AI",
                "desc": "Get DPO Job. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dpo_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dpo-job",
                        "ref_data": "dpo-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-dpo-job",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/dpoJobs/{dpo_job_id}",
                "operation_id": "Gateway_DeleteDpoJob",
                "display_name": "Delete DPO job",
                "short_desc": "Delete DPO Job in Fireworks AI",
                "desc": "Delete DPO Job. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.** **Deletion is permanent.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dpo_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dpo-job",
                        "ref_data": "dpo-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "cancel-dpo-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/dpoJobs/{dpo_job_id}:cancel",
                "operation_id": "Gateway_CancelDpoJob",
                "display_name": "Cancel DPO job",
                "short_desc": "Cancel DPO Job in Fireworks AI",
                "desc": "Cancel DPO Job. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dpo_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dpo-job",
                        "ref_data": "dpo-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-dpo-job-metrics-file-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/dpoJobs/{dpo_job_id}:getMetricsFileEndpoint",
                "operation_id": "Gateway_GetDpoJobMetricsFileEndpoint",
                "display_name": "Get DPO job metrics file endpoint",
                "short_desc": "Get DPO Job Metrics File Endpoint in Fireworks AI",
                "desc": "Get DPO Job Metrics File Endpoint. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dpo_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dpo-job",
                        "ref_data": "dpo-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "resume-dpo-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/dpoJobs/{dpo_job_id}:resume",
                "operation_id": "Gateway_ResumeDpoJob",
                "display_name": "Resume DPO job",
                "short_desc": "Resume DPO Job in Fireworks AI",
                "desc": "Resume DPO Job. Train on preferred responses and manage preference optimization jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Preference Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dpo_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "DPO job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dpo-job",
                        "ref_data": "dpo-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-evaluation-jobs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluationJobs",
                "operation_id": "Gateway_ListEvaluationJobs",
                "display_name": "List evaluation jobs",
                "short_desc": "List Evaluation Jobs in Fireworks AI",
                "desc": "List Evaluation Jobs. Run and inspect model quality evaluations. **Creating jobs can incur inference charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Evaluation Jobs",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-evaluation-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluationJobs",
                "operation_id": "Gateway_CreateEvaluationJob",
                "display_name": "Create evaluation job",
                "short_desc": "Create Evaluation Job in Fireworks AI",
                "desc": "Create Evaluation Job. Run and inspect model quality evaluations. **Creating jobs can incur inference charges.**",
                "groups": (
                    "Evaluation Jobs",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluationJob": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "state": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "evaluator": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "evaluators",
                                "supports_custom_values": True,
                                "depends_on": (
                                    "account_id",
                                ),
                            },
                            "awsS3Config": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                        "sensitive": True,
                                    },
                                },
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluation-job",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluationJobs/{evaluation_job_id}",
                "operation_id": "Gateway_GetEvaluationJob",
                "display_name": "Get evaluation job",
                "short_desc": "Get Evaluation Job in Fireworks AI",
                "desc": "Get Evaluation Job. Run and inspect model quality evaluations. **Creating jobs can incur inference charges.**",
                "groups": (
                    "Evaluation Jobs",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation-job",
                        "ref_data": "evaluation-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-evaluation-job",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/evaluationJobs/{evaluation_job_id}",
                "operation_id": "Gateway_DeleteEvaluationJob",
                "display_name": "Delete evaluation job",
                "short_desc": "Delete Evaluation Job in Fireworks AI",
                "desc": "Delete Evaluation Job. Run and inspect model quality evaluations. **Creating jobs can incur inference charges.** **Deletion is permanent.**",
                "groups": (
                    "Evaluation Jobs",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation-job",
                        "ref_data": "evaluation-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluation-job-execution-log-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluationJobs/{evaluation_job_id}:getExecutionLogEndpoint",
                "operation_id": "Gateway_GetEvaluationJobExecutionLogEndpoint",
                "display_name": "Get evaluation job execution log endpoint",
                "short_desc": "Get Evaluation Job Execution Log Endpoint in Fireworks AI",
                "desc": "Get Evaluation Job Execution Log Endpoint. Run and inspect model quality evaluations. **Creating jobs can incur inference charges.**",
                "groups": (
                    "Evaluation Jobs",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation-job",
                        "ref_data": "evaluation-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-evaluations",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluations",
                "operation_id": "Gateway_ListEvaluations",
                "display_name": "List evaluations",
                "short_desc": "List Evaluations in Fireworks AI",
                "desc": "List Evaluations. Define and inspect model quality checks. **Running evaluations can incur inference charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-evaluation",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluations",
                "operation_id": "Gateway_CreateEvaluation",
                "display_name": "Create evaluation",
                "short_desc": "Create Evaluation in Fireworks AI",
                "desc": "Create Evaluation. Define and inspect model quality checks. **Running evaluations can incur inference charges.**",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "assertions": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "assertionType": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "ASSERTION_TYPE_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "ASSERTION_TYPE_LLM",
                                                "display_name": "Assertion type LLM",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "ASSERTION_TYPE_CODE",
                                                "display_name": "Assertion type code",
                                            },
                                        ),
                                    },
                                },
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluation",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluations/{evaluation_id}",
                "operation_id": "Gateway_GetEvaluation",
                "display_name": "Get evaluation",
                "short_desc": "Get Evaluation in Fireworks AI",
                "desc": "Get Evaluation. Define and inspect model quality checks. **Running evaluations can incur inference charges.**",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation",
                        "ref_data": "evaluations",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-evaluation",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/evaluations/{evaluation_id}",
                "operation_id": "Gateway_DeleteEvaluation",
                "display_name": "Delete evaluation",
                "short_desc": "Delete Evaluation in Fireworks AI",
                "desc": "Delete Evaluation. Define and inspect model quality checks. **Running evaluations can incur inference charges.** **Deletion is permanent.**",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation",
                        "ref_data": "evaluations",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "preview-evaluation",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/accounts/{account_id}/evaluations/{evaluation_id}:preview",
                "operation_id": "Gateway_PreviewEvaluation",
                "display_name": "Preview evaluation",
                "short_desc": "Preview Evaluation in Fireworks AI",
                "desc": "Preview Evaluation. Define and inspect model quality checks. **Running evaluations can incur inference charges.**",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluation_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluation ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluation",
                        "ref_data": "evaluations",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "validate-assertions",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/accounts/{account_id}/evaluations:validateAssertions",
                "operation_id": "Gateway_ValidateAssertions",
                "display_name": "Validate assertions",
                "short_desc": "Validate Assertions in Fireworks AI",
                "desc": "Validate Assertions. Define and inspect model quality checks. **Running evaluations can incur inference charges.**",
                "groups": (
                    "Evaluations",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "assertions": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "assertionType": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "ASSERTION_TYPE_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "ASSERTION_TYPE_LLM",
                                        "display_name": "Assertion type LLM",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "ASSERTION_TYPE_CODE",
                                        "display_name": "Assertion type code",
                                    },
                                ),
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-evaluators",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators",
                "operation_id": "Gateway_ListEvaluators",
                "display_name": "List evaluators",
                "short_desc": "List Evaluators in Fireworks AI",
                "desc": "List Evaluators. Manage the scoring logic used to evaluate model responses. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluator",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}",
                "operation_id": "Gateway_GetEvaluator",
                "display_name": "Get evaluator",
                "short_desc": "Get Evaluator in Fireworks AI",
                "desc": "Get Evaluator. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-evaluator",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}",
                "operation_id": "Gateway_UpdateEvaluator",
                "display_name": "Update evaluator",
                "short_desc": "Update Evaluator in Fireworks AI",
                "desc": "Update Evaluator. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "prepareCodeUpload": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Prepare code upload",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "criteria": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "type": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "TYPE_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CODE_SNIPPETS",
                                        "display_name": "Code snippets",
                                    },
                                ),
                            },
                        },
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "source": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "type": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "TYPE_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "TYPE_UPLOAD",
                                        "display_name": "Type upload",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "TYPE_GITHUB",
                                        "display_name": "Type GitHub",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "TYPE_TEMPORARY",
                                        "display_name": "Type temporary",
                                    },
                                ),
                            },
                        },
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-evaluator",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}",
                "operation_id": "Gateway_DeleteEvaluator",
                "display_name": "Delete evaluator",
                "short_desc": "Delete Evaluator in Fireworks AI",
                "desc": "Delete Evaluator. Manage the scoring logic used to evaluate model responses. **Deletion is permanent.**",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-evaluator-versions",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}/versions",
                "operation_id": "Gateway_ListEvaluatorVersions",
                "display_name": "List evaluator versions",
                "short_desc": "List Evaluator Versions in Fireworks AI",
                "desc": "List Evaluator Versions. Manage the scoring logic used to evaluate model responses. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluator-version",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}/versions/{version_id}",
                "operation_id": "Gateway_GetEvaluatorVersion",
                "display_name": "Get evaluator version",
                "short_desc": "Get Evaluator Version in Fireworks AI",
                "desc": "Get Evaluator Version. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                        "ref_data": "evaluator-versions",
                        "depends_on": (
                            "account_id",
                            "evaluator_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-evaluator-version",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}/versions/{version_id}",
                "operation_id": "Gateway_DeleteEvaluatorVersion",
                "display_name": "Delete evaluator version",
                "short_desc": "Delete Evaluator Version in Fireworks AI",
                "desc": "Delete Evaluator Version. Manage the scoring logic used to evaluate model responses. **Deletion is permanent.**",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                        "ref_data": "evaluator-versions",
                        "depends_on": (
                            "account_id",
                            "evaluator_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "alias-evaluator-version",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}/versions/{version_id}:alias",
                "operation_id": "Gateway_AliasEvaluatorVersion",
                "display_name": "Alias evaluator version",
                "short_desc": "Alias Evaluator Version in Fireworks AI",
                "desc": "Alias Evaluator Version. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "rollback-evaluator",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}/versions/{version_id}:rollback",
                "operation_id": "Gateway_RollbackEvaluator",
                "display_name": "Rollback evaluator",
                "short_desc": "Rollback Evaluator in Fireworks AI",
                "desc": "Rollback Evaluator. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluator-build-log-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}:getBuildLogEndpoint",
                "operation_id": "Gateway_GetEvaluatorBuildLogEndpoint",
                "display_name": "Get evaluator build log endpoint",
                "short_desc": "Get Evaluator Build Log Endpoint in Fireworks AI",
                "desc": "Get Evaluator Build Log Endpoint. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluator-source-code-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}:getSourceCodeSignedUrl",
                "operation_id": "Gateway_GetEvaluatorSourceCodeEndpoint",
                "display_name": "Get evaluator source code endpoint",
                "short_desc": "Get Evaluator Source Code Endpoint in Fireworks AI",
                "desc": "Get Evaluator Source Code Endpoint. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-evaluator-upload-endpoint",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}:getUploadEndpoint",
                "operation_id": "Gateway_GetEvaluatorUploadEndpoint",
                "display_name": "Get evaluator upload endpoint",
                "short_desc": "Get Evaluator Upload Endpoint in Fireworks AI",
                "desc": "Get Evaluator Upload Endpoint. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "validate-evaluator-upload",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluators/{evaluator_id}:validateUpload",
                "operation_id": "Gateway_ValidateEvaluatorUpload",
                "display_name": "Validate evaluator upload",
                "short_desc": "Validate Evaluator Upload in Fireworks AI",
                "desc": "Validate Evaluator Upload. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Evaluator ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-evaluator",
                        "ref_data": "evaluators",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "preview-evaluator",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/accounts/{account_id}/evaluators:previewEvaluator",
                "operation_id": "Gateway_PreviewEvaluator",
                "display_name": "Preview evaluator",
                "short_desc": "Preview Evaluator in Fireworks AI",
                "desc": "Preview Evaluator. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "state": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "criteria": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "type": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "CODE_SNIPPETS",
                                                "display_name": "Code snippets",
                                            },
                                        ),
                                    },
                                },
                            },
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "source": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "type": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UPLOAD",
                                                "display_name": "Type upload",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_GITHUB",
                                                "display_name": "Type GitHub",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_TEMPORARY",
                                                "display_name": "Type temporary",
                                            },
                                        ),
                                    },
                                },
                            },
                            "encryptionState": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-evaluator",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/evaluatorsV2",
                "operation_id": "Gateway_CreateEvaluatorV2",
                "display_name": "Create evaluator",
                "short_desc": "Create Evaluator in Fireworks AI",
                "desc": "Create Evaluator. Manage the scoring logic used to evaluate model responses.",
                "groups": (
                    "Evaluators",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "evaluator": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "state": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "criteria": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "type": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "CODE_SNIPPETS",
                                                "display_name": "Code snippets",
                                            },
                                        ),
                                    },
                                },
                            },
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "source": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "type": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_UPLOAD",
                                                "display_name": "Type upload",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_GITHUB",
                                                "display_name": "Type GitHub",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "TYPE_TEMPORARY",
                                                "display_name": "Type temporary",
                                            },
                                        ),
                                    },
                                },
                            },
                            "encryptionState": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-models",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/models",
                "operation_id": "Gateway_ListModels",
                "display_name": "List models",
                "short_desc": "List Models in Fireworks AI",
                "desc": "List Models. Manage model artifacts and select models for inference or training. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-model",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models",
                "operation_id": "Gateway_CreateModel",
                "display_name": "Create model",
                "short_desc": "Create Model in Fireworks AI",
                "desc": "Create Model. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "state": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "status": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                            "kind": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "KIND_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "HF_BASE_MODEL",
                                        "display_name": "Hugging Face base model",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "HF_PEFT_ADDON",
                                        "display_name": "Hugging Face PEFT add-on",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "HF_TEFT_ADDON",
                                        "display_name": "Hugging Face TEFT add-on",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "FLUMINA_BASE_MODEL",
                                        "display_name": "Flumina base model",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "FLUMINA_ADDON",
                                        "display_name": "Flumina add-on",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DRAFT_ADDON",
                                        "display_name": "Draft add-on",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "LIVE_MERGE",
                                        "display_name": "Live merge",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "CUSTOM_MODEL",
                                        "display_name": "Custom model",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "EMBEDDING_MODEL",
                                        "display_name": "Embedding model",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "SNAPSHOT_MODEL",
                                        "display_name": "Snapshot model",
                                    },
                                ),
                            },
                            "baseModelDetails": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "checkpointFormat": <RestSchemaFieldOverlayInfo>{
                                        "allowed_values": (
                                            <AllowedValueInfo>{
                                                "value": "CHECKPOINT_FORMAT_UNSPECIFIED",
                                                "display_name": "Unspecified",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "NATIVE",
                                                "display_name": "Native",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "HUGGINGFACE",
                                                "display_name": "Hugging Face",
                                            },
                                            <AllowedValueInfo>{
                                                "value": "UNINITIALIZED",
                                                "display_name": "Uninitialized",
                                            },
                                        ),
                                    },
                                    "defaultPrecision": <RestSchemaFieldOverlayInfo>{
                                        "ignore": True,
                                    },
                                },
                            },
                            "peftDetails": <RestSchemaFieldOverlayInfo>{
                                "fields": {
                                    "baseModel": <RestSchemaFieldOverlayInfo>{
                                        "ref_data": "public-models",
                                        "supports_custom_values": True,
                                    },
                                },
                            },
                            "snapshotType": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "FULL_SNAPSHOT",
                                        "display_name": "Full snapshot",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "INCREMENTAL_SNAPSHOT",
                                        "display_name": "Incremental snapshot",
                                    },
                                ),
                            },
                            "encryptionState": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                        },
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-model",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/models/{model_id}",
                "operation_id": "Gateway_GetModel",
                "display_name": "Get model",
                "short_desc": "Get Model in Fireworks AI",
                "desc": "Get Model. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-model",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/models/{model_id}",
                "operation_id": "Gateway_UpdateModel",
                "display_name": "Update model",
                "short_desc": "Update Model in Fireworks AI",
                "desc": "Update Model. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "rewardModelDetails": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "uploadValidation": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "kind": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "KIND_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "HF_BASE_MODEL",
                                "display_name": "Hugging Face base model",
                            },
                            <AllowedValueInfo>{
                                "value": "HF_PEFT_ADDON",
                                "display_name": "Hugging Face PEFT add-on",
                            },
                            <AllowedValueInfo>{
                                "value": "HF_TEFT_ADDON",
                                "display_name": "Hugging Face TEFT add-on",
                            },
                            <AllowedValueInfo>{
                                "value": "FLUMINA_BASE_MODEL",
                                "display_name": "Flumina base model",
                            },
                            <AllowedValueInfo>{
                                "value": "FLUMINA_ADDON",
                                "display_name": "Flumina add-on",
                            },
                            <AllowedValueInfo>{
                                "value": "DRAFT_ADDON",
                                "display_name": "Draft add-on",
                            },
                            <AllowedValueInfo>{
                                "value": "LIVE_MERGE",
                                "display_name": "Live merge",
                            },
                            <AllowedValueInfo>{
                                "value": "CUSTOM_MODEL",
                                "display_name": "Custom model",
                            },
                            <AllowedValueInfo>{
                                "value": "EMBEDDING_MODEL",
                                "display_name": "Embedding model",
                            },
                            <AllowedValueInfo>{
                                "value": "SNAPSHOT_MODEL",
                                "display_name": "Snapshot model",
                            },
                        ),
                    },
                    "baseModelDetails": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "checkpointFormat": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "CHECKPOINT_FORMAT_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "NATIVE",
                                        "display_name": "Native",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "HUGGINGFACE",
                                        "display_name": "Hugging Face",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "UNINITIALIZED",
                                        "display_name": "Uninitialized",
                                    },
                                ),
                            },
                            "defaultPrecision": <RestSchemaFieldOverlayInfo>{
                                "ignore": True,
                            },
                        },
                    },
                    "peftDetails": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "baseModel": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "public-models",
                                "supports_custom_values": True,
                            },
                        },
                    },
                    "snapshotType": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "FULL_SNAPSHOT",
                                "display_name": "Full snapshot",
                            },
                            <AllowedValueInfo>{
                                "value": "INCREMENTAL_SNAPSHOT",
                                "display_name": "Incremental snapshot",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-model",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/models/{model_id}",
                "operation_id": "Gateway_DeleteModel",
                "display_name": "Delete model",
                "short_desc": "Delete Model in Fireworks AI",
                "desc": "Delete Model. Manage model artifacts and select models for inference or training. **Deletion is permanent.**",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-model-version",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models/{model_id}/versions",
                "operation_id": "Gateway_CreateModelVersion",
                "display_name": "Create model version",
                "short_desc": "Create Model Version in Fireworks AI",
                "desc": "Create Model Version. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "versionId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "snapshot": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "deploy-model-version",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models/{model_id}/versions/{version_id}:deploy",
                "operation_id": "Gateway_DeployModelVersion",
                "display_name": "Deploy model version",
                "short_desc": "Deploy Model Version in Fireworks AI",
                "desc": "Deploy Model Version. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                    },
                    "deployment": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "deployments",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "rolloutStrategy": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "ROLLOUT_STRATEGY_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "ROLLOUT_STRATEGY_STANDARD",
                                "display_name": "Standard",
                            },
                            <AllowedValueInfo>{
                                "value": "ROLLOUT_STRATEGY_HOT_RELOAD",
                                "display_name": "Hot reload",
                            },
                        ),
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-model-version-count",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/models/{model_id}/versions:count",
                "operation_id": "Gateway_GetModelVersionCount",
                "display_name": "Get model version count",
                "short_desc": "Get Model Version Count in Fireworks AI",
                "desc": "Get Model Version Count. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-model-download-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/models/{model_id}:getDownloadEndpoint",
                "operation_id": "Gateway_GetModelDownloadEndpoint",
                "display_name": "Get model download endpoint",
                "short_desc": "Get Model Download Endpoint in Fireworks AI",
                "desc": "Get Model Download Endpoint. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-model-upload-endpoint",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models/{model_id}:getUploadEndpoint",
                "operation_id": "Gateway_GetModelUploadEndpoint",
                "display_name": "Get model upload endpoint",
                "short_desc": "Get Model Upload Endpoint in Fireworks AI",
                "desc": "Get Model Upload Endpoint. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "import-model",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models/{model_id}:import",
                "operation_id": "Gateway_ImportModel",
                "display_name": "Import model",
                "short_desc": "Import Model in Fireworks AI",
                "desc": "Import Model. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "awsS3Source": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "accessSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobSource": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "sasTokenSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "prepare-model",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/models/{model_id}:prepare",
                "operation_id": "Gateway_PrepareModel",
                "display_name": "Prepare model",
                "short_desc": "Prepare Model in Fireworks AI",
                "desc": "Prepare Model. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "precision": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PRECISION_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "FP16",
                                "display_name": "FP16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8",
                                "display_name": "FP8",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM",
                                "display_name": "FP8 MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_AR",
                                "display_name": "FP8 AR",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN",
                                "display_name": "FP8 MM KV ATTN",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_KV",
                                "display_name": "FP8 KV",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_V2",
                                "display_name": "FP8 MM V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_V2",
                                "display_name": "FP8 V2",
                            },
                            <AllowedValueInfo>{
                                "value": "FP8_MM_KV_ATTN_V2",
                                "display_name": "FP8 MM KV ATTN V2",
                            },
                            <AllowedValueInfo>{
                                "value": "NF4",
                                "display_name": "NF4",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4",
                                "display_name": "FP4",
                            },
                            <AllowedValueInfo>{
                                "value": "BF16",
                                "display_name": "BF16",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_BLOCKSCALED_MM",
                                "display_name": "FP4 blockscaled MM",
                            },
                            <AllowedValueInfo>{
                                "value": "FP4_MX_MOE",
                                "display_name": "FP4 MX MOE",
                            },
                        ),
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "validate-model-upload",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/models/{model_id}:validateUpload",
                "operation_id": "Gateway_ValidateModelUpload",
                "display_name": "Validate model upload",
                "short_desc": "Validate Model Upload in Fireworks AI",
                "desc": "Validate Model Upload. Manage model artifacts and select models for inference or training.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "skipHfConfigValidation": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Skip HF config validation",
                    },
                    "trustRemoteCode": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Trust remote code",
                    },
                    "configOnly": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Config only",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "model_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Model ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-model",
                        "ref_data": "models",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-pricing-plans",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/pricingPlans",
                "operation_id": "Gateway_ListPricingPlans",
                "display_name": "List pricing plans",
                "short_desc": "List Pricing Plans in Fireworks AI",
                "desc": "List Pricing Plans. Inspect billing information to track spending. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Billing",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-pricing-plan",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/pricingPlans/{pricing_plan_id}",
                "operation_id": "Gateway_GetPricingPlan",
                "display_name": "Get pricing plan",
                "short_desc": "Get Pricing Plan in Fireworks AI",
                "desc": "Get Pricing Plan. Inspect billing information to track spending.",
                "groups": (
                    "Billing",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "pricing_plan_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Pricing plan ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-pricing-plan",
                        "ref_data": "pricing-plans",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-quotas",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/quotas",
                "operation_id": "Gateway_ListQuotas",
                "display_name": "List quotas",
                "short_desc": "List Quotas in Fireworks AI",
                "desc": "List Quotas. Monitor usage, limits, and costs for your account. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-quota",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/quotas/{quota_id}",
                "operation_id": "Gateway_GetQuota",
                "display_name": "Get quota",
                "short_desc": "Get Quota in Fireworks AI",
                "desc": "Get Quota. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "quota_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Quota ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-quota",
                        "ref_data": "quotas",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-reinforcement-fine-tuning-jobs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs",
                "operation_id": "Gateway_ListReinforcementFineTuningJobs",
                "display_name": "List reinforcement fine tuning jobs",
                "short_desc": "List Reinforcement Fine Tuning Jobs in Fireworks AI",
                "desc": "List Reinforcement Fine Tuning Jobs. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-reinforcement-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs",
                "operation_id": "Gateway_CreateReinforcementFineTuningJob",
                "display_name": "Create reinforcement fine tuning job",
                "short_desc": "Create Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Create Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "reinforcementFineTuningJobId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "evaluationDataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "trainingConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "baseModel": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "public-models",
                                "supports_custom_values": True,
                            },
                        },
                    },
                    "evaluator": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "evaluators",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "wandbConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "apiKey": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "awsS3Config": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobStorageConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "jobProgress": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "lossConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "method": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "METHOD_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GRPO",
                                        "display_name": "Grpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DAPO",
                                        "display_name": "Dapo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DPO",
                                        "display_name": "Dpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "ORPO",
                                        "display_name": "Orpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GSPO_TOKEN",
                                        "display_name": "GSPO token",
                                    },
                                ),
                            },
                        },
                    },
                    "purpose": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PURPOSE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "PURPOSE_PILOT",
                                "display_name": "Pilot",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-reinforcement-fine-tuning-job",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}",
                "operation_id": "Gateway_GetReinforcementFineTuningJob",
                "display_name": "Get reinforcement fine tuning job",
                "short_desc": "Get Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Get Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-reinforcement-fine-tuning-job",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}",
                "operation_id": "Gateway_UpdateReinforcementFineTuningJob",
                "display_name": "Update reinforcement fine tuning job",
                "short_desc": "Update Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Update Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "evaluationDataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "trainingConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "baseModel": <RestSchemaFieldOverlayInfo>{
                                "ref_data": "public-models",
                                "supports_custom_values": True,
                            },
                        },
                    },
                    "evaluator": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "evaluators",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "wandbConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "apiKey": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "awsS3Config": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobStorageConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "jobProgress": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "lossConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "method": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "METHOD_UNSPECIFIED",
                                        "display_name": "Unspecified",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GRPO",
                                        "display_name": "Grpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DAPO",
                                        "display_name": "Dapo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "DPO",
                                        "display_name": "Dpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "ORPO",
                                        "display_name": "Orpo",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "GSPO_TOKEN",
                                        "display_name": "GSPO token",
                                    },
                                ),
                            },
                        },
                    },
                    "purpose": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PURPOSE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "PURPOSE_PILOT",
                                "display_name": "Pilot",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-reinforcement-fine-tuning-job",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}",
                "operation_id": "Gateway_DeleteReinforcementFineTuningJob",
                "display_name": "Delete reinforcement fine tuning job",
                "short_desc": "Delete Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Delete Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.** **Deletion is permanent.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "cancel-reinforcement-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}:cancel",
                "operation_id": "Gateway_CancelReinforcementFineTuningJob",
                "display_name": "Cancel reinforcement fine tuning job",
                "short_desc": "Cancel Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Cancel Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-reinforcement-fine-tuning-job-metrics-file-endpoint",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}:getMetricsFileEndpoint",
                "operation_id": "Gateway_GetReinforcementFineTuningJobMetricsFileEndpoint",
                "display_name": "Get reinforcement fine tuning job metrics file endpoint",
                "short_desc": "Get Reinforcement Fine Tuning Job Metrics File Endpoint in Fireworks AI",
                "desc": "Get Reinforcement Fine Tuning Job Metrics File Endpoint. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "resume-reinforcement-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/reinforcementFineTuningJobs/{reinforcement_fine_tuning_job_id}:resume",
                "operation_id": "Gateway_ResumeReinforcementFineTuningJob",
                "display_name": "Resume reinforcement fine tuning job",
                "short_desc": "Resume Reinforcement Fine Tuning Job in Fireworks AI",
                "desc": "Resume Reinforcement Fine Tuning Job. Manage reinforcement learning jobs for task-specific models. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Reinforcement Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "reinforcement_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Reinforcement fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-reinforcement-fine-tuning-job",
                        "ref_data": "reinforcement-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-routers",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/routers",
                "operation_id": "Gateway_ListRouters",
                "display_name": "List routers",
                "short_desc": "List Routers in Fireworks AI",
                "desc": "List Routers. Distribute inference traffic across model deployments. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Routers",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-router",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/routers",
                "operation_id": "Gateway_CreateRouter",
                "display_name": "Create router",
                "short_desc": "Create Router in Fireworks AI",
                "desc": "Create Router. Distribute inference traffic across model deployments.",
                "groups": (
                    "Routers",
                ),
                "flatten_body": True,
                "fields": {
                    "routerId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Router ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-router",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/routers/{router_id}",
                "operation_id": "Gateway_GetRouter",
                "display_name": "Get router",
                "short_desc": "Get Router in Fireworks AI",
                "desc": "Get Router. Distribute inference traffic across model deployments.",
                "groups": (
                    "Routers",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "router_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Router ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-router",
                        "ref_data": "routers",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-router",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/routers/{router_id}",
                "operation_id": "Gateway_UpdateRouter",
                "display_name": "Update router",
                "short_desc": "Update Router in Fireworks AI",
                "desc": "Update Router. Distribute inference traffic across model deployments.",
                "groups": (
                    "Routers",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "router_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Router ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-router",
                        "ref_data": "routers",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-router",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/routers/{router_id}",
                "operation_id": "Gateway_DeleteRouter",
                "display_name": "Delete router",
                "short_desc": "Delete Router in Fireworks AI",
                "desc": "Delete Router. Distribute inference traffic across model deployments. **Deletion is permanent.**",
                "groups": (
                    "Routers",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "router_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Router ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-router",
                        "ref_data": "routers",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-serverless-models",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/serverlessModels",
                "operation_id": "Gateway_ListServerlessModels",
                "display_name": "List serverless models",
                "short_desc": "List Serverless Models in Fireworks AI",
                "desc": "List Serverless Models. Manage model artifacts and select models for inference or training. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Models",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-account-serverless-rate-limits",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/serverlessRateLimits",
                "operation_id": "Gateway_ListAccountServerlessRateLimits",
                "display_name": "List account serverless rate limits",
                "short_desc": "List Account Serverless Rate Limits in Fireworks AI",
                "desc": "List Account Serverless Rate Limits. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "deployment": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Deployment",
                    },
                    "start": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start",
                        "codec": "iso-8601-utc",
                    },
                    "end": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End",
                        "codec": "iso-8601-utc",
                    },
                    "interval": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Interval",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-account-serverless-token-usage",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/serverlessTokenUsage",
                "operation_id": "Gateway_GetAccountServerlessTokenUsage",
                "display_name": "Get account serverless token usage",
                "short_desc": "Get Account Serverless Token Usage in Fireworks AI",
                "desc": "Get Account Serverless Token Usage. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "start": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Start",
                        "codec": "iso-8601-utc",
                    },
                    "end": <RestSchemaFieldOverlayInfo>{
                        "display_name": "End",
                        "codec": "iso-8601-utc",
                    },
                    "interval": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Interval",
                    },
                    "includePeakTokensPerMinuteByBaseModel": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Include peak tokens per minute by base model",
                    },
                    "includeAverageTokensPerMinuteByBaseModel": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Include average tokens per minute by base model",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-supervised-fine-tuning-jobs",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs",
                "operation_id": "Gateway_ListSupervisedFineTuningJobs",
                "display_name": "List supervised fine tuning jobs",
                "short_desc": "List Supervised Fine Tuning Jobs in Fireworks AI",
                "desc": "List Supervised Fine Tuning Jobs. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.** Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "create-supervised-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs",
                "operation_id": "Gateway_CreateSupervisedFineTuningJob",
                "display_name": "Create supervised fine tuning job",
                "short_desc": "Create Supervised Fine Tuning Job in Fireworks AI",
                "desc": "Create Supervised Fine Tuning Job. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    # the signature in the URL gives access to the file
                    "metricsFileSignedUrl": <RestSchemaFieldOverlayInfo>{
                        "sensitive": True,
                    },
                    "thinkingTraceHistoryMode": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_INTERLEAVED",
                                "display_name": "Current turn only",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_PRESERVED",
                                "display_name": "All turns",
                            },
                        ),
                    },
                    "supervisedFineTuningJobId": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Supervised fine tuning job ID",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "awsS3Config": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobStorageConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "baseModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "wandbConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "apiKey": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "evaluationDataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "jobProgress": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "estimatedCost": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "purpose": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PURPOSE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "PURPOSE_PILOT",
                                "display_name": "Pilot",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-supervised-fine-tuning-job",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs/{supervised_fine_tuning_job_id}",
                "operation_id": "Gateway_GetSupervisedFineTuningJob",
                "display_name": "Get supervised fine tuning job",
                "short_desc": "Get Supervised Fine Tuning Job in Fireworks AI",
                "desc": "Get Supervised Fine Tuning Job. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "supervised_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Supervised fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-supervised-fine-tuning-job",
                        "ref_data": "supervised-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-supervised-fine-tuning-job",
                "method": "DELETE",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs/{supervised_fine_tuning_job_id}",
                "operation_id": "Gateway_DeleteSupervisedFineTuningJob",
                "display_name": "Delete supervised fine tuning job",
                "short_desc": "Delete Supervised Fine Tuning Job in Fireworks AI",
                "desc": "Delete Supervised Fine Tuning Job. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.** **Deletion is permanent.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "supervised_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Supervised fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-supervised-fine-tuning-job",
                        "ref_data": "supervised-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "cancel-supervised-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs/{supervised_fine_tuning_job_id}:cancel",
                "operation_id": "Gateway_CancelSupervisedFineTuningJob",
                "display_name": "Cancel supervised fine tuning job",
                "short_desc": "Cancel Supervised Fine Tuning Job in Fireworks AI",
                "desc": "Cancel Supervised Fine Tuning Job. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "supervised_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Supervised fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-supervised-fine-tuning-job",
                        "ref_data": "supervised-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "resume-supervised-fine-tuning-job",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs/{supervised_fine_tuning_job_id}:resume",
                "operation_id": "Gateway_ResumeSupervisedFineTuningJob",
                "display_name": "Resume supervised fine tuning job",
                "short_desc": "Resume Supervised Fine Tuning Job in Fireworks AI",
                "desc": "Resume Supervised Fine Tuning Job. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "supervised_fine_tuning_job_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Supervised fine tuning job ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-supervised-fine-tuning-job",
                        "ref_data": "supervised-fine-tuning-jobs",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "estimate-supervised-fine-tuning-job-cost",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/accounts/{account_id}/supervisedFineTuningJobs:estimateCost",
                "operation_id": "Gateway_EstimateSupervisedFineTuningJobCost",
                "display_name": "Estimate supervised fine tuning job cost",
                "short_desc": "Estimate Supervised Fine Tuning Job Cost in Fireworks AI",
                "desc": "Estimate Supervised Fine Tuning Job Cost. Train models on business examples and manage the resulting jobs. **Creating or resuming training incurs charges.**",
                "groups": (
                    "Supervised Fine-Tuning",
                ),
                "flatten_body": True,
                "fields": {
                    # the signature in the URL gives access to the file
                    "metricsFileSignedUrl": <RestSchemaFieldOverlayInfo>{
                        "sensitive": True,
                    },
                    "thinkingTraceHistoryMode": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_INTERLEAVED",
                                "display_name": "Current turn only",
                            },
                            <AllowedValueInfo>{
                                "value": "THINKING_TRACE_HISTORY_MODE_PRESERVED",
                                "display_name": "All turns",
                            },
                        ),
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "awsS3Config": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "azureBlobStorageConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "credentialsSecret": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "state": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "status": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "baseModel": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "public-models",
                        "supports_custom_values": True,
                    },
                    "wandbConfig": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "apiKey": <RestSchemaFieldOverlayInfo>{
                                "sensitive": True,
                            },
                        },
                    },
                    "evaluationDataset": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "datasets",
                        "supports_custom_values": True,
                        "depends_on": (
                            "account_id",
                        ),
                    },
                    "jobProgress": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "estimatedCost": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "purpose": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "PURPOSE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "PURPOSE_PILOT",
                                "display_name": "Pilot",
                            },
                        ),
                    },
                    "encryptionState": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "displayName": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-training-shapes",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/trainingShapes",
                "operation_id": "Gateway_ListTrainingShapes",
                "display_name": "List training shapes",
                "short_desc": "List Training Shapes in Fireworks AI",
                "desc": "List Training Shapes. Inspect supported training configurations. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Training Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-training-shape",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/trainingShapes/{training_shape_id}",
                "operation_id": "Gateway_GetTrainingShape",
                "display_name": "Get training shape",
                "short_desc": "Get Training Shape in Fireworks AI",
                "desc": "Get Training Shape. Inspect supported training configurations.",
                "groups": (
                    "Training Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "training_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Training shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-training-shape",
                        "ref_data": "training-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-training-shape-versions",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/trainingShapes/{training_shape_id}/versions",
                "operation_id": "Gateway_ListTrainingShapeVersions",
                "display_name": "List training shape versions",
                "short_desc": "List Training Shape Versions in Fireworks AI",
                "desc": "List Training Shape Versions. Inspect supported training configurations. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Training Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "filter": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Filter",
                        "desc": "Filter the results using the [Fireworks filter syntax](https://docs.fireworks.ai/api-reference/list-models).",
                        "preselected": True,
                    },
                    "orderBy": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Order by",
                        "desc": "Order results by supported resource fields, for example `name`.",
                    },
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "training_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Training shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-training-shape",
                        "ref_data": "training-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-training-shape-version",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/trainingShapes/{training_shape_id}/versions/{version_id}",
                "operation_id": "Gateway_GetTrainingShapeVersion",
                "display_name": "Get training shape version",
                "short_desc": "Get Training Shape Version in Fireworks AI",
                "desc": "Get Training Shape Version. Inspect supported training configurations.",
                "groups": (
                    "Training Shapes",
                ),
                "flatten_body": True,
                "fields": {
                    "readMask": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Read mask",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "training_shape_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Training shape ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-training-shape",
                        "ref_data": "training-shapes",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "version_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Version ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-version",
                        "ref_data": "training-shape-versions",
                        "depends_on": (
                            "account_id",
                            "training_shape_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-account-usage-limits",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/usageLimits",
                "operation_id": "Gateway_GetAccountUsageLimits",
                "display_name": "Get account usage limits",
                "short_desc": "Get Account Usage Limits in Fireworks AI",
                "desc": "Get Account Usage Limits. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "update-account-usage-limits",
                "method": "PATCH",
                "path": "/v1/accounts/{account_id}/usageLimits",
                "operation_id": "Gateway_UpdateAccountUsageLimits",
                "display_name": "Update account usage limits",
                "short_desc": "Update Account Usage Limits in Fireworks AI",
                "desc": "Update Account Usage Limits. Monitor usage, limits, and costs for your account.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "enforcementMode": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "ENFORCEMENT_MODE_UNSPECIFIED",
                                "display_name": "Unspecified",
                            },
                            <AllowedValueInfo>{
                                "value": "DISABLED",
                                "display_name": "Disabled",
                            },
                            <AllowedValueInfo>{
                                "value": "WARN",
                                "display_name": "Warn",
                            },
                            <AllowedValueInfo>{
                                "value": "BLOCK",
                                "display_name": "Block",
                            },
                        ),
                    },
                    "used": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-user-usage-limits",
                "method": "GET",
                "path": "/v1/accounts/{account_id}/userUsageLimits",
                "operation_id": "Gateway_ListUserUsageLimits",
                "display_name": "List user usage limits",
                "short_desc": "List User Usage Limits in Fireworks AI",
                "desc": "List User Usage Limits. Monitor usage, limits, and costs for your account. Use `pageToken` with the returned `nextPageToken` to retrieve further pages.",
                "groups": (
                    "Usage",
                ),
                "flatten_body": True,
                "fields": {
                    "pageSize": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page size",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "pageToken": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Page token",
                        "desc": "Use `nextPageToken` from the previous result to fetch another page.",
                    },
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                },
            },
        );

        const list<hash<RestSchemaActionInfo>> UploadManifest = (
            <RestSchemaActionInfo>{
                "action": "upload-dataset-file",
                "method": "POST",
                "path": "/v1/accounts/{account_id}/datasets/{dataset_id}:upload",
                "operation_id": "Gateway_UploadDatasetFile",
                "display_name": "Upload dataset file",
                "short_desc": "Upload Dataset File in Fireworks AI",
                "desc": "Upload Dataset File. Prepare and manage the data used by batch inference and fine-tuning.",
                "groups": (
                    "Datasets",
                ),
                "flatten_body": True,
                "fields": {
                    "account_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Account ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-account",
                        "ref_data": "accounts",
                        "has_dependents": True,
                        "on_change": (
                            "refetch",
                        ),
                        "desc": "Select an account or enter its ID or full `accounts/<id>` resource name.",
                    },
                    "dataset_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Dataset ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "codec": "fireworks-resource-id",
                        "example_value": "my-dataset",
                        "ref_data": "datasets",
                        "depends_on": (
                            "account_id",
                        ),
                        "desc": "Select a resource or enter its ID or full resource name.",
                    },
                    "file": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "required": True,
                    },
                },
            },
        );

        const list<hash<RestSchemaActionInfo>> TextManifest = (
            <RestSchemaActionInfo>{
                "action": "text-completion",
                "method": "POST",
                "path": "/v1/completions",
                "operation_id": "create_completion_v1_completions_post",
                "display_name": "Text completion",
                "short_desc": "Text Completion in Fireworks AI",
                "desc": "Text Completion. Generate responses for conversations, agents, or text-processing workflows. **Inference is billed by Fireworks.** This action returns a completed response.",
                "groups": (
                    "Chat",
                ),
                "flatten_body": True,
                "fields": {
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "inference-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "service_tier": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "auto",
                                "display_name": "Automatic",
                            },
                            <AllowedValueInfo>{
                                "value": "default",
                                "display_name": "Default",
                            },
                            <AllowedValueInfo>{
                                "value": "flex",
                                "display_name": "Flex",
                            },
                            <AllowedValueInfo>{
                                "value": "spot",
                                "display_name": "Spot",
                            },
                            <AllowedValueInfo>{
                                "value": "priority",
                                "display_name": "Priority",
                            },
                        ),
                    },
                    "context_length_exceeded_behavior": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "error",
                                "display_name": "Error",
                            },
                            <AllowedValueInfo>{
                                "value": "truncate",
                                "display_name": "Truncate",
                            },
                        ),
                    },
                    "stream": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "stream_options": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "temperature": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                    "max_tokens": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "example_value": 128,
                    },
                    "prompt": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "example_value": "Summarize this customer request:",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "chat-completion",
                "method": "POST",
                "path": "/v1/chat/completions",
                "operation_id": "create_chat_completion_v1_chat_completions_post",
                "display_name": "Chat completion",
                "short_desc": "Chat Completion in Fireworks AI",
                "desc": "Chat Completion. Generate responses for conversations, agents, or text-processing workflows. **Inference is billed by Fireworks.** This action returns a completed response.",
                "groups": (
                    "Chat",
                ),
                "flatten_body": True,
                "fields": {
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "inference-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "tools": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "type": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "function",
                                        "display_name": "Function",
                                    },
                                ),
                            },
                        },
                    },
                    "service_tier": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "auto",
                                "display_name": "Automatic",
                            },
                            <AllowedValueInfo>{
                                "value": "default",
                                "display_name": "Default",
                            },
                            <AllowedValueInfo>{
                                "value": "flex",
                                "display_name": "Flex",
                            },
                            <AllowedValueInfo>{
                                "value": "spot",
                                "display_name": "Spot",
                            },
                            <AllowedValueInfo>{
                                "value": "priority",
                                "display_name": "Priority",
                            },
                        ),
                    },
                    "context_length_exceeded_behavior": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "error",
                                "display_name": "Error",
                            },
                            <AllowedValueInfo>{
                                "value": "truncate",
                                "display_name": "Truncate",
                            },
                        ),
                    },
                    "stream": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "stream_options": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "temperature": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                    "max_tokens": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "example_value": 128,
                    },
                    "messages": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "example_value": (
                            {
                                "role": "user",
                                "content": "Summarize the customer request.",
                            },
                        ),
                        "required_groups": (
                            "chat-input",
                        ),
                    },
                    "prompt_token_ids": <RestSchemaFieldOverlayInfo>{
                        "required_groups": (
                            "chat-input",
                        ),
                    },
                },
                "response_fields": {
                    "created": <RestSchemaFieldOverlayInfo>{
                        "codec": "unix-seconds",
                    },
                },
            },
        );

        const list<hash<RestSchemaActionInfo>> ResponsesManifest = (
            <RestSchemaActionInfo>{
                "action": "create-response",
                "method": "POST",
                "path": "/v1/responses",
                "operation_id": "create_response_v1_responses_post",
                "display_name": "Create response",
                "short_desc": "Create Response in Fireworks AI",
                "desc": "Create Response. Create and manage persistent model responses for agent workflows. **Creating responses incurs inference charges.**",
                "groups": (
                    "Responses",
                ),
                "flatten_body": True,
                "fields": {
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "inference-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "stream": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "temperature": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                    "input": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "list-responses",
                "method": "GET",
                "path": "/v1/responses",
                "operation_id": "list_responses_v1_responses_get",
                "display_name": "List responses",
                "short_desc": "List Responses in Fireworks AI",
                "desc": "List Responses. Create and manage persistent model responses for agent workflows. **Creating responses incurs inference charges.**",
                "groups": (
                    "Responses",
                ),
                "flatten_body": True,
                "fields": {
                    "limit": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Limit",
                        "preselected": True,
                        "example_value": 20,
                    },
                    "after": <RestSchemaFieldOverlayInfo>{
                        "display_name": "After",
                    },
                    "before": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Before",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "get-response",
                "method": "GET",
                "path": "/v1/responses/{response_id}",
                "operation_id": "get_response_v1_responses__response_id__get",
                "display_name": "Get response",
                "short_desc": "Get Response in Fireworks AI",
                "desc": "Get Response. Create and manage persistent model responses for agent workflows. **Creating responses incurs inference charges.**",
                "groups": (
                    "Responses",
                ),
                "flatten_body": True,
                "fields": {
                    "response_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Response ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "example_value": "my-response",
                        "ref_data": "responses",
                    },
                },
            },
            <RestSchemaActionInfo>{
                "action": "delete-response",
                "method": "DELETE",
                "path": "/v1/responses/{response_id}",
                "operation_id": "delete_response_v1_responses__response_id__delete",
                "display_name": "Delete response",
                "short_desc": "Delete Response in Fireworks AI",
                "desc": "Delete Response. Create and manage persistent model responses for agent workflows. **Creating responses incurs inference charges.** **Deletion is permanent.**",
                "groups": (
                    "Responses",
                ),
                "flatten_body": True,
                "fields": {
                    "response_id": <RestSchemaFieldOverlayInfo>{
                        "display_name": "Response ID",
                        "preselected": True,
                        "supports_custom_values": True,
                        "example_value": "my-response",
                        "ref_data": "responses",
                    },
                },
            },
        );

        const list<hash<RestSchemaActionInfo>> MessagesManifest = (
            <RestSchemaActionInfo>{
                "action": "create-message",
                "method": "POST",
                "mutates_state": False,
                "path": "/v1/messages",
                "operation_id": "messages_post",
                "display_name": "Create message",
                "short_desc": "Create Message in Fireworks AI",
                "desc": "Create Message. Generate responses for conversations, agents, or text-processing workflows. **Inference is billed by Fireworks.** This action returns a completed response.",
                "groups": (
                    "Chat",
                ),
                "flatten_body": True,
                "fields": {
                    "service_tier": <RestSchemaFieldOverlayInfo>{
                        "allowed_values": (
                            <AllowedValueInfo>{
                                "value": "auto",
                                "display_name": "Automatic",
                            },
                            <AllowedValueInfo>{
                                "value": "standard_only",
                                "display_name": "Standard only",
                            },
                            <AllowedValueInfo>{
                                "value": "priority",
                                "display_name": "Priority",
                            },
                            <AllowedValueInfo>{
                                "value": "spot",
                                "display_name": "Spot",
                            },
                        ),
                    },
                    "model": <RestSchemaFieldOverlayInfo>{
                        "ref_data": "inference-models",
                        "supports_custom_values": True,
                        "preselected": True,
                    },
                    "messages": <RestSchemaFieldOverlayInfo>{
                        "fields": {
                            "role": <RestSchemaFieldOverlayInfo>{
                                "allowed_values": (
                                    <AllowedValueInfo>{
                                        "value": "user",
                                        "display_name": "User",
                                    },
                                    <AllowedValueInfo>{
                                        "value": "assistant",
                                        "display_name": "Assistant",
                                    },
                                ),
                            },
                        },
                        "preselected": True,
                        "example_value": (
                            {
                                "role": "user",
                                "content": "Summarize the customer request.",
                            },
                        ),
                    },
                    "stream": <RestSchemaFieldOverlayInfo>{
                        "ignore": True,
                    },
                    "temperature": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                    },
                    "max_tokens": <RestSchemaFieldOverlayInfo>{
                        "preselected": True,
                        "example_value": 128,
                    },
                },
            },
        );

    }
}
}
