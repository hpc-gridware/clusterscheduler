#!/usr/bin/env python3

#___INFO__MARK_BEGIN_NEW__
"""
Copyright 2025-2026 HPC-Gridware GmbH

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
"""
#___INFO__MARK_END_NEW__

import os
import sys
import time
from typing import Callable, Dict, List, Optional, Set


class JSV:
    # A plain class instead of a dataclass, so that the library runs on python 3.6,
    # the system python3 of some supported platforms (dataclasses need 3.7).
    def __init__(self,
                 logging_enabled: bool = False,
                 logfile: Optional[str] = None,
                 state: str = "initialized",
                 quit_flag: bool = False,
                 params: Optional[Dict[str, str]] = None,
                 envs: Optional[Dict[str, str]] = None,
                 all_envs: Optional[Set[str]] = None,
                 on_start: Optional[Callable[[], None]] = None,
                 on_verify: Optional[Callable[[], None]] = None) -> None:
        # ---- config ----
        self.logging_enabled = logging_enabled
        self.logfile = logfile if logfile is not None else f"/tmp/jsv_{os.getpid()}.log"

        # ---- protocol state ----
        self.state = state  # initialized | started | verifying
        self.quit_flag = quit_flag

        # ---- storage ----
        self.params = params if params is not None else {}
        self.envs = envs if envs is not None else {}
        self.all_envs = all_envs if all_envs is not None else set()

        # ---- callbacks ----
        # Users can override these by assignment: jsv.on_start = ..., jsv.on_verify = ...
        self.on_start = on_start
        self.on_verify = on_verify

    # ---------------------------
    # Low-level I/O + logging
    # ---------------------------

    def _script_log(self, msg: str) -> None:
        if not self.logging_enabled:
            return
        try:
            # CS-3302: the log holds every job's parameters and environment. It is created for
            # the JSV's user only (0600), a symbolic link is not followed, and a file that
            # belongs to another user is not written to.
            flags = os.O_WRONLY | os.O_CREAT | os.O_APPEND | getattr(os, "O_NOFOLLOW", 0)
            fd = os.open(self.logfile, flags, 0o600)
            try:
                if os.fstat(fd).st_uid != os.geteuid():
                    return
                os.write(fd, (msg + "\n").encode("utf-8", "surrogateescape"))
            finally:
                os.close(fd)
        except Exception:
            # logging must never break protocol
            pass

    def send(self, cmd: str) -> None:
        # CS-3322: a value with a line break would add protocol lines of its own;
        # such a line is never sent, the JSV reports an error and the job is rejected
        if "\n" in cmd or "\r" in cmd:
            self._script_log("refusing to send a line with a line break")
            cmd = "ERROR JSV script tried to send a value with a line break"
        # CS-3313: bytes that are no valid UTF-8 came in as surrogates and go out unchanged
        sys.stdout.buffer.write((cmd + "\n").encode("utf-8", "surrogateescape"))
        sys.stdout.buffer.flush()
        self._script_log(f"<<< {cmd}")

    def log_info(self, msg: str) -> None:
        self.send(f"LOG INFO {msg}")

    def log_warning(self, msg: str) -> None:
        self.send(f"LOG WARNING {msg}")

    def log_error(self, msg: str) -> None:
        self.send(f"LOG ERROR {msg}")

    # ---------------------------
    # Params API
    # ---------------------------

    def clear_params(self) -> None:
        self.params.clear()

    def is_param(self, suffix: str) -> bool:
        return suffix in self.params

    def get_param(self, suffix: str) -> str:
        return self.params.get(suffix, "")

    def set_param(self, suffix: str, value: str) -> None:
        self.params[suffix] = value
        self.send(f"PARAM {suffix} {value}")

    def del_param(self, suffix: str) -> None:
        if suffix in self.params:
            del self.params[suffix]
        self.send(f"PARAM {suffix}")

    # ---------------------------
    # Sub-params API (comma-separated key=value list)
    # ---------------------------

    @staticmethod
    def _split_subparams(raw: str) -> List[str]:
        """Split a comma separated list, ignoring commas inside brackets.

        A resource map request carries its parameters in brackets after the amount,
        "gpu=4[id=gpu1*,same=id]", and a string type may be matched with a character
        class, "h=node[1,2]". Splitting on every comma tears those apart: the value
        becomes "gpu=4[id=gpu1*" and the remainder looks like a second entry with a
        name nobody wrote. Since a JSV may modify and send the list back, that
        corruption reaches qmaster.
        """
        tokens: List[str] = []
        token = ""
        depth = 0
        for c in raw:
            if c == "[":
                depth += 1
            elif c == "]":
                # CS-3305: like sge_centry.cc, an unmatched "]" never takes the depth below 0
                if depth > 0:
                    depth -= 1
            if c == "," and depth == 0:
                tokens.append(token)
                token = ""
            else:
                token += c
        tokens.append(token)
        return tokens

    @staticmethod
    def _parse_subparams(raw: str) -> Dict[str, Optional[str]]:
        # CS-3313: a sub-parameter without "=" has the value None, "k=" has the empty value,
        # so that writing the list back keeps "k=" instead of turning it into "k"
        out: Dict[str, Optional[str]] = {}
        if not raw:
            return out
        for token in JSV._split_subparams(raw):
            token = token.strip()
            if not token:
                continue
            if "=" in token:
                k, v = token.split("=", 1)
                out[k] = v
            else:
                out[token] = None
        return out

    @staticmethod
    def _format_subparams(d: Dict[str, Optional[str]]) -> str:
        # Keep insertion order (dicts keep it in CPython 3.6, guaranteed from 3.7).
        parts: List[str] = []
        for k, v in d.items():
            parts.append(k if v is None else f"{k}={v}")
        return ",".join(parts)

    def sub_is_param(self, suffix: str, sub: str) -> bool:
        return sub in self._parse_subparams(self.get_param(suffix))

    def sub_get_param(self, suffix: str, sub: str) -> str:
        return self._parse_subparams(self.get_param(suffix)).get(sub) or ""

    def sub_add_param(self, suffix: str, sub: str, value: str = "") -> None:
        d: Dict[str, Optional[str]] = self._parse_subparams(self.get_param(suffix)) if self.is_param(suffix) else {}
        # an added sub-parameter without a value is written without "=", as before
        d[sub] = value if value != "" else None
        newval: str = self._format_subparams(d)
        self.params[suffix] = newval
        self.send(f"PARAM {suffix} {newval}")

    def sub_del_param(self, suffix: str, sub: str) -> None:
        if not self.is_param(suffix):
            return
        d: Dict[str, Optional[str]] = self._parse_subparams(self.get_param(suffix))
        d.pop(sub, None)
        newval: str = self._format_subparams(d)
        self.params[suffix] = newval
        self.send(f"PARAM {suffix} {newval}")

    # ---------------------------
    # Env API
    # ---------------------------

    def clear_envs(self) -> None:
        self.envs.clear()
        self.all_envs.clear()

    def is_env(self, name: str) -> bool:
        return name in self.envs

    def get_env(self, name: str) -> str:
        return self.envs.get(name, "")

    # CS-3315: escape sequences of environment values in the JSV protocol
    _ENV_DECODE = {"\\": "\\", "n": "\n", "r": "\r", "t": "\t", "a": "\a", "b": "\b", "v": "\v"}
    _ENV_ENCODE = {v: "\\" + k for k, v in _ENV_DECODE.items()}

    @staticmethod
    def _env_decode(value: str) -> str:
        out: List[str] = []
        i = 0
        while i < len(value):
            if value[i] == "\\" and i + 1 < len(value) and value[i + 1] in JSV._ENV_DECODE:
                out.append(JSV._ENV_DECODE[value[i + 1]])
                i += 2
            else:
                out.append(value[i])
                i += 1
        return "".join(out)

    @staticmethod
    def _env_encode(value: str) -> str:
        return "".join(JSV._ENV_ENCODE.get(c, c) for c in value)

    def add_env(self, name: str, value: str) -> None:
        self.envs[name] = value
        self.all_envs.add(name)
        self.send(f"ENV ADD {name} {self._env_encode(value)}")

    def mod_env(self, name: str, value: str) -> None:
        self.envs[name] = value
        self.all_envs.add(name)
        self.send(f"ENV MOD {name} {self._env_encode(value)}")

    def del_env(self, name: str) -> None:
        if name in self.envs:
            del self.envs[name]
        self.send(f"ENV DEL {name}")

    # ---------------------------
    # RESULT helpers
    # ---------------------------

    def _require_verifying(self) -> bool:
        if self.state != "verifying":
            self.send(f"ERROR JSV script will send RESULT command but is in state {self.state}")
            return False
        return True

    def accept(self, msg: str = "") -> None:
        if self._require_verifying():
            self.send(f"RESULT STATE ACCEPT {msg}".rstrip())
            self.state = "initialized"

    def correct(self, msg: str = "") -> None:
        if self._require_verifying():
            self.send(f"RESULT STATE CORRECT {msg}".rstrip())
            self.state = "initialized"

    def reject(self, msg: str = "") -> None:
        if self._require_verifying():
            self.send(f"RESULT STATE REJECT {msg}".rstrip())
            self.state = "initialized"

    def reject_wait(self, msg: str = "") -> None:
        if self._require_verifying():
            self.send(f"RESULT STATE REJECT_WAIT {msg}".rstrip())
            self.state = "initialized"

    # ---------------------------
    # Protocol command handlers
    # ---------------------------

    def _handle_start(self) -> None:
        """Handle START: forget the previous job, call on_start and answer STARTED.

        CS-3415: the process serves many jobs, nothing of an earlier one may be seen.
        """
        if self.state == "initialized":
            self.clear_params()
            self.clear_envs()
            if self.on_start:
                self.on_start()
            self.send("STARTED")
            self.state = "started"
        else:
            self.send(f"ERROR JSV script got START command but is in state {self.state}")

    def _handle_begin(self) -> None:
        if self.state == "started":
            self.state = "verifying"
            # Call verify policy, as Tcl include does
            if self.on_verify:
                self.on_verify()
            else:
                self.accept()
            # Then clear for next job cycle
            self.clear_params()
            self.clear_envs()
        else:
            self.send(f"ERROR JSV script got BEGIN command but is in state {self.state}")

    # ---------------------------
    # Main loop
    # ---------------------------

    def main(self) -> None:
        self._script_log(f"{sys.argv[0]} started on {time.ctime()}")
        self._script_log("")

        while not self.quit_flag:
            # CS-3313: read bytes, a job value that is no valid UTF-8 must not end the JSV
            raw = sys.stdin.buffer.readline()
            if not raw:
                break

            line = raw.decode("utf-8", "surrogateescape").rstrip("\n")
            if not line.strip():
                continue

            self._script_log(f">>> {line}")
            # CS-3313: the fields are separated by single blanks; the value is the rest of the line
            # and keeps its blanks
            parts = line.split(" ")
            cmd = parts[0]

            if cmd == "QUIT":
                self.quit_flag = True

            elif cmd == "START":
                self._handle_start()

            elif cmd == "BEGIN":
                self._handle_begin()

            elif cmd == "PARAM":
                if self.state == "started":
                    if len(parts) < 2:
                        self.send("ERROR JSV script got PARAM command without key")
                        continue
                    _, key, *rest = line.split(" ", 2)
                    value = rest[0] if rest else ""
                    self.params[key] = value
                else:
                    self.send(f"ERROR JSV script got PARAM command but is in state {self.state}")

            elif cmd == "ENV":
                if self.state == "started" and len(parts) >= 3 and parts[1] == "ADD":
                    _, _, key, *rest = line.split(" ", 3)
                    value = rest[0] if rest else ""
                    # CS-3315: the value arrives escaped, the JSV sees the real one
                    self.envs[key] = self._env_decode(value)
                    self.all_envs.add(key)
                else:
                    self.send(f"ERROR JSV script got ENV command but is in state {self.state}")

            elif cmd == "SHOW":
                for k, v in self.params.items():
                    self.log_info(f"got param {k}={v}")
                for k, v in self.envs.items():
                    # CS-3328: the value is shown escaped, a line break in it cannot be sent
                    self.log_info(f"got env {k}={self._env_encode(v)}")

            else:
                self.send(f'ERROR JSV script got unknown command "{cmd}"')

        self._script_log(f"{sys.argv[0]} terminating on {time.ctime()}")
