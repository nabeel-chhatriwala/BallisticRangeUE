# minimal glb reader: meshes -> list of (name, positions Nx3, indices Mx3)
import json, struct, numpy as np
CT = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}
NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}
def read(path):
    b = open(path, 'rb').read()
    jl = struct.unpack('<I', b[12:16])[0]; J = json.loads(b[20:20 + jl]); off = 20 + jl
    bl = struct.unpack('<I', b[off:off + 4])[0]; bin_ = b[off + 8: off + 8 + bl]
    def acc(i):
        a = J['accessors'][i]; bv = J['bufferViews'][a['bufferView']]
        dt = CT[a['componentType']]; n = NC[a['type']]
        st = bv.get('byteStride', 0); o = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
        if st and st != n * np.dtype(dt).itemsize:
            raw = np.frombuffer(bin_, np.uint8, count=st * a['count'], offset=o).reshape(a['count'], st)
            return raw[:, :n * np.dtype(dt).itemsize].copy().view(dt).reshape(a['count'], n)
        return np.frombuffer(bin_, dt, count=a['count'] * n, offset=o).reshape(a['count'], n)
    out = []
    for nd in J['nodes']:
        if 'mesh' not in nd: continue
        m = J['meshes'][nd['mesh']]
        for p in m['primitives']:
            P = acc(p['attributes']['POSITION']).astype(np.float64)
            I = acc(p['indices']).reshape(-1, 3).astype(np.int64)
            out.append((nd.get('name', m.get('name')), P, I, nd.get('translation'), nd.get('scale'), nd.get('rotation')))
    return out
