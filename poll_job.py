import time, sys, os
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

job_id = int(sys.argv[1])

config = Configuration(api_key={"ApiKeyAuthentication": API_KEY})
client = ApiClient(config)
jobs_api = JobsApi(client)

print(f"Polling job {job_id}...")
start = time.time()
while True:
    status = jobs_api.get_job_status(PROJECT_ID, job_id)
    if status.success:
        j = status.job
        elapsed = int(time.time() - start)
        if j.finished is not None:
            print(f"  [{elapsed}s] finished={j.finished}")
            if j.finished_successful:
                print("JOB SUCCEEDED!")
            else:
                print(f"JOB FAILED!")
            break
        else:
            if elapsed > 0 and elapsed % 30 == 0:
                print(f"  [{elapsed}s] still running...")
    else:
        print(f"  status error: {status.error}")
        break
    time.sleep(10)
