import concurrent.futures
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest
import uuid

CLI = sys.argv.pop(1)
KEY = json.dumps({"project_id": "filled-below", "analysis_type": "synthetic", "comparison_framework": {"bc": "a"*64, "materials": "b"*64, "mesh": "c"*64, "monitors": "d"*64}, "research_purpose": "synthetic prevalidation only"})

class Identity(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="identity-prevalidation-", dir="/tmp")
        self.addCleanup(self.tmp.cleanup)
        self.p = pathlib.Path(self.tmp.name)
        (self.p / "预验证专用不可发布").touch()
    def call(self, *args, ok=True):
        r = subprocess.run([CLI, *map(str,args)], capture_output=True, text=True)
        self.assertEqual(r.returncode == 0, ok, r.stderr)
        return json.loads(r.stdout) if ok else r
    def setup_ids(self):
        p = self.call("init", self.p)["project_id"]
        key = json.loads(KEY); key["project_id"] = p
        self.key = key
        t = self.call("new-task", self.p, json.dumps(key))["task_id"]
        d = self.call("new-design", self.p, t, "a"*64)["design_id"]
        return p,t,d
    def test_cross_process_reopen_and_raw_key(self):
        p,t,d = self.setup_ids()
        for value in (p,t,d):
            self.assertEqual(uuid.UUID(value).version, 4)
        self.assertEqual(len({p,t,d}),3)
        r = self.call("show", self.p, t,d)
        self.assertEqual((r["project_id"],r["task_id"],r["design_id"]),(p,t,d))
        task = json.loads((self.p/".chipcae/identity/tasks"/(t+".json")).read_text())
        self.assertEqual(task["business_key"],self.key)
        self.assertEqual(task["business_key_status"], "待确认")
        self.assertIsNone(r["design_parent_id"])
    def test_duplicate_version_no_overwrite(self):
        _,t,d = self.setup_ids()
        f=self.p/".chipcae/identity/designs"/(d+".json"); before=f.read_bytes()
        self.call("new-design",self.p,t,"a"*64,ok=False)
        self.assertEqual(f.read_bytes(),before)
    def test_missing_and_tampered_fail_without_regeneration(self):
        _,t,d = self.setup_ids()
        f=self.p/".chipcae/identity/designs"/(d+".json"); old=f.read_text()
        j=json.loads(old); j["design_id"]="00000000-0000-4000-8000-000000000000"; f.write_text(json.dumps(j))
        self.call("show",self.p,t,d,ok=False)
        f.unlink(); self.call("show",self.p,t,d,ok=False)
        self.call("init",self.p,ok=False); self.assertFalse(f.exists())
    def test_symlink_fifo_and_directory_rejected(self):
        import os
        _,t,d=self.setup_ids()
        f=self.p/".chipcae/identity/designs"/(d+".json"); old=f.read_bytes(); f.unlink()
        target=self.p/"outside"; target.write_bytes(old); f.symlink_to(target)
        self.call("show",self.p,t,d,ok=False); f.unlink()
        os.mkfifo(f); self.call("show",self.p,t,d,ok=False); f.unlink()
        f.mkdir(); self.call("show",self.p,t,d,ok=False)
    def test_concurrent_init_only_one_wins(self):
        def init(_): return subprocess.run([CLI,"init",str(self.p)],capture_output=True).returncode
        with concurrent.futures.ThreadPoolExecutor(2) as pool: codes=list(pool.map(init,range(2)))
        self.assertEqual(sorted(codes),[0,1])
    def test_parent_binding_and_no_business_key_dedup(self):
        _,t,d=self.setup_ids()
        t2=self.call("new-task",self.p,json.dumps(self.key))["task_id"]
        self.assertNotEqual(t,t2)
        self.call("new-design",self.p,t2,"b"*64,d,ok=False)
        child=self.call("new-design",self.p,t,"b"*64,d)
        self.assertEqual(child["design_parent_id"],d)
    def test_deleted_project_and_task_are_not_regenerated(self):
        _,t,d=self.setup_ids()
        root=self.p/".chipcae/identity"
        (root/"tasks"/(t+".json")).unlink()
        self.call("show",self.p,t,d,ok=False)
        self.call("new-design",self.p,t,"b"*64,ok=False)
        (root/"project.json").unlink()
        self.call("init",self.p,ok=False)
        self.assertFalse((root/"project.json").exists())
    def test_symlink_identity_directory_rejected(self):
        self.setup_ids()
        root=self.p/".chipcae/identity"
        root.rename(self.p/"moved")
        root.symlink_to(self.p/"moved",target_is_directory=True)
        self.call("show",self.p,ok=False)
    def test_deleted_version_cannot_be_allocated_again(self):
        _,t,d=self.setup_ids()
        f=self.p/".chipcae/identity/designs"/(d+".json")
        f.unlink()
        self.call("new-design",self.p,t,"a"*64,ok=False)
        self.assertFalse(f.exists())
    def test_valid_json_tamper_is_rejected(self):
        _,t,d=self.setup_ids()
        f=self.p/".chipcae/identity/designs"/(d+".json")
        j=json.loads(f.read_text()); j["source_hash"]="f"*64; f.write_text(json.dumps(j))
        self.call("show",self.p,t,d,ok=False)
    def test_deleted_identity_directory_is_not_reinitialized(self):
        import shutil
        self.setup_ids()
        root=self.p/".chipcae/identity"
        shutil.rmtree(root)
        self.call("init",self.p,ok=False)
        self.assertFalse(root.exists())
    def test_invalid_inputs(self):
        _,t,_=self.setup_ids()
        self.call("new-task",self.p,"{}",ok=False)
        self.call("new-design",self.p,t,"invalid",ok=False)
        self.call("show",self.p,"../project","../project",ok=False)

unittest.main(verbosity=2)
