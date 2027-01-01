#!/bin/bash
# get_data.sh <folder> : the strokes and notes that the training uses, about 1 GB. See README.md for their licences
set -e
mkdir -p "$1"/{uji,qd,hw,gnhk} && cd "$1"
get() { [ -f "$2" ] || curl -sSLf -o "$2" "$1"; echo "$3  $2" | sha256sum -c --quiet; }
get "https://archive.ics.uci.edu/static/public/177/uji+pen+characters+version+2.zip" uji/uji2.zip 0881b522911b99d9922820289441b50fd3d307f71cd7f9cc70e86872424a5f90
python3 -I -c "import zipfile; zipfile.ZipFile('uji/uji2.zip').extract('ujipenchars2.txt', 'uji')"
get "https://registry.npmjs.org/hanzi-writer-data/-/hanzi-writer-data-2.0.1.tgz" hw/hw.tgz 72baf3d82b114e60d6e40ea05f24d2262a05cd39d544e2f322ba2fceb7beff15
tar -xzf hw/hw.tgz -C hw
H=https://huggingface.co/datasets/radhakrishnadeshpande/gnhk-pagelevel/resolve/main/data
get $H/train-00000-of-00002.parquet gnhk/train0.parquet 2d82b8bc074c198b32db3f8eb008bf1d4c1d432590b946b64a08c2d15f48fff3
get $H/train-00001-of-00002.parquet gnhk/train1.parquet 91a18c41ea80d011636416f7a19e6bc519ec03d562baab3fe23a1188edcadb08
get $H/test-00000-of-00001.parquet gnhk/test.parquet 0394cdaad9ef1254c752dd5a0c016784041af3c58d29ee537a8869b6c8e48922
# The beginning of each kind of drawing is enough
while IFS=, read -r -d, n || [ -n "$n" ]; do
  n=${n%$'\n'}
  f=qd/${n// /_}.nd
  [ -f "$f" ] || curl -sSLf -r 0-1199999 -o "$f" "https://storage.googleapis.com/quickdraw_dataset/full/simplified/${n// /%20}.ndjson"
done <<< "airplane,anvil,apple,banana,bicycle,bird,book,brain,bridge,bucket,butterfly,cake,calculator,camera,car,cat,cell phone,chair,circle,clock,cloud,compass,computer,cup,diamond,dog,door,ear,envelope,eye,eyeglasses,face,fan,fence,fish,flower,foot,guitar,hand,hat,hexagon,house,ice cream,key,ladder,laptop,leaf,light bulb,lighthouse,lightning,line,map,microphone,moon,mountain,mouth,mug,nose,octagon,pencil,piano,pizza,power outlet,radio,rain,river,sailboat,scissors,skull,smiley face,snail,snake,spider,square,squiggle,stairs,star,stethoscope,stop sign,sun,syringe,t-shirt,table,television,tooth,traffic light,train,tree,triangle,umbrella,windmill,zigzag"
