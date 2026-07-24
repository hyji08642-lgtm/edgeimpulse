import os
from edgeimpulse_api import ApiClient, Configuration, JobsApi


def _load_api_key():
    env_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".env")
    with open(env_path) as f:
        for line in f:
            if line.strip().startswith("EI_API_KEY="):
                return line.strip().split("=", 1)[1]
    raise RuntimeError("EI_API_KEY not found in .env")


API_KEY = _load_api_key()
PROJECT_ID = 1068321
config = Configuration(api_key={"ApiKeyAuthentication": API_KEY})
client = ApiClient(config)
jobs_api = JobsApi(client)

status = jobs_api.get_job_status(PROJECT_ID, 51725586)
j = status.job
print("All non-underscore attrs:")
for a in dir(j):
    if not a.startswith("_"):
        print(f"  {a}")
print()
print("status.success:", status.success)
if hasattr(status, 'job'):
    print("job type:", type(j).__name__)
    try:
        import json
        print(json.dumps(json.loads(j.to_json()), indent=2))
    except:
        print("No to_json")
