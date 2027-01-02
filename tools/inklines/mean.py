"""mean.py <out.bin> <a.pt> <b.pt> ... : the mean of networks that come from the same training. Often better than each of them"""
import sys
import torch
from train import Net

parts = [torch.load(path, map_location='cpu', weights_only=True) for path in sys.argv[2:]]
mean = {name: sum(part[name] for part in parts) / len(parts) for name in parts[0]}
net = Net()
net.load_state_dict(mean)
net.write(sys.argv[1])
torch.save(mean, sys.argv[1].replace('.bin', '.pt'))
