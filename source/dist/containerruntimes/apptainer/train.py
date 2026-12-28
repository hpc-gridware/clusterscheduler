#___INFO__MARK_BEGIN_NEW__
###########################################################################
#
#  Copyright 2026 HPC-Gridware GmbH
#
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
#
###########################################################################
#___INFO__MARK_END_NEW__

"""Small training on several nodes, shows which GPU each process uses.

Without a GPU it runs on the CPU, so the job can be tried on any host.
"""

import os
import socket

import torch
import torch.distributed as dist
from torch.nn.parallel import DistributedDataParallel

local_rank = int(os.environ["LOCAL_RANK"])
use_gpu = torch.cuda.is_available()
dist.init_process_group("nccl" if use_gpu else "gloo")
rank = dist.get_rank()

if use_gpu:
    torch.cuda.set_device(local_rank)
    device = torch.device("cuda", local_rank)
    name = getattr(torch.cuda.get_device_properties(device), "uuid", "without UUID")
else:
    device = torch.device("cpu")
    name = "none, CPU only"
print(f"rank {rank} of {dist.get_world_size()} on {socket.gethostname()}, "
      f"local rank {local_rank}, GPU {name}", flush=True)

torch.manual_seed(rank)
model = DistributedDataParallel(torch.nn.Linear(100, 1).to(device),
                                device_ids=[local_rank] if use_gpu else None)
optimizer = torch.optim.SGD(model.parameters(), lr=0.01)
for step in range(1, 101):
    data = torch.randn(256, 100, device=device)
    loss = ((model(data) - data.sum(dim=1, keepdim=True)) ** 2).mean()
    optimizer.zero_grad()
    loss.backward()
    optimizer.step()
    if step % 25 == 0:
        dist.all_reduce(loss)
        if rank == 0:
            print(f"step {step}, loss {loss.item() / dist.get_world_size():.4f}", flush=True)

dist.destroy_process_group()
