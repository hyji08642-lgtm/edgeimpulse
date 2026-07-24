import time, json, sys, os
from edgeimpulse_api import (
    ApiClient, Configuration, ImpulseApi, JobsApi, DSPApi, DeploymentApi
)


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

impulse_api = ImpulseApi(client)
jobs_api = JobsApi(client)
dsp_api = DSPApi(client)
deploy_api = DeploymentApi(client)

def poll_job(job_id, timeout=3600):
    start = time.time()
    while time.time() - start < timeout:
        status = jobs_api.get_job_status(PROJECT_ID, job_id)
        if status.success and status.job.finished:
            if status.job.error:
                return False, status.job.error
            return True, None
        elapsed = int(time.time() - start)
        if elapsed % 30 == 0:
            print(f"  ... waiting ({elapsed}s)...")
        time.sleep(5)
    return False, "Timeout"

print("=== Step 1: Delete existing impulse ===")
try:
    impulse_api.delete_impulse(PROJECT_ID)
    print("Deleted existing impulse")
except Exception as e:
    print(f"No impulse to delete (or delete failed): {e}")

print("\n=== Step 2: Create impulse (Image 96x96 + Transfer Learning) ===")
impulse = {
    "inputBlocks": [{
        "id": 1,
        "type": "image",
        "name": "Image",
        "title": "Images",
        "imageWidth": 96,
        "imageHeight": 96,
        "resizeMode": "squash",
    }],
    "dspBlocks": [{
        "id": 2,
        "type": "image",
        "name": "Image",
        "title": "Image",
        "implementationVersion": 1,
        "axes": ["Image"],
        "input": 1,
    }],
    "learnBlocks": [{
        "id": 3,
        "type": "keras-transfer-image",
        "name": "Transfer learning",
        "title": "Transfer Learning (Images)",
        "dsp": [2],
    }],
}
resp = impulse_api.create_impulse(PROJECT_ID, impulse=impulse)
if not resp.success:
    print(f"FAILED: {resp.error}")
    sys.exit(1)
print("Impulse created successfully, id:", resp.id)

print("\n=== Step 3: Configure DSP (Image block) ===")
dsp_config = {
    "implementationVersion": 1,
    "axes": [{"name": "Image"}],
    "name": "Image",
    "title": "Image",
}
resp = dsp_api.set_dsp_config(PROJECT_ID, 2, dsp_config_request=dsp_config)
if not resp.success:
    print(f"FAILED: {resp.error}")
    sys.exit(1)
print("DSP configured")

print("\n=== Step 4: Generate features ===")
feat_req = {
    "dsp_blocks": [2],
    "learn_blocks": [3],
}
resp = dsp_api.generate_features_job(PROJECT_ID, generate_features_request=feat_req)
if not resp.success:
    print(f"FAILED: {resp.error}")
    sys.exit(1)
job_id = resp.id
print(f"Feature generation job: {job_id}")
success, err = poll_job(job_id)
if not success:
    print(f"FAILED: {err}")
    sys.exit(1)
print("Features generated!")

print("\n=== Step 5: Train model ===")
keras_params = {
    "mode": "visual",
    "training_cycles": 20,
    "learning_rate": 0.0005,
    "train_test_split": 0.8,
    "skip_embeddings_and_memory": True,
    "data_augmentation": {"enabled": True},
}
resp = jobs_api.train_keras_job(PROJECT_ID, 3, set_keras_parameter_request=keras_params)
if not resp.success:
    print(f"FAILED: {resp.error}")
    sys.exit(1)
job_id = resp.id
print(f"Training job: {job_id}")
success, err = poll_job(job_id)
if not success:
    print(f"FAILED: {err}")
    sys.exit(1)
print("Model trained!")

print("\n=== Step 6: List deployment targets ===")
targets = deploy_api.list_deployment_targets_for_project(PROJECT_ID)
for t in targets.targets:
    print(f"  - {t.name} (format: {t.format}, engines: {[e for e in t.supportedEngines]})")

print("\n=== ALL DONE ===")
