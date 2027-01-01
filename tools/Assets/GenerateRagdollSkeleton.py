"""Generates the skinned test skeleton used by Create > Ragdoll skeleton.

    python tools/Assets/GenerateRagdollSkeleton.py [output.fbx]

The model is 1.8 m tall, in metres, Y up, facing +Z, with Mixamo-style bone names.
Every vertex follows one joint, so bones stay rigid while the ragdoll moves.
"""
import math
import pathlib
import sys

JOINTS = [  # name, parent, position of the joint in metres
    ("Hips", None, (0, .98, 0)),
    # The torso joints sit in the middle of the body: ragdoll colliders run from joint to joint.
    ("Spine", "Hips", (0, 1.06, 0)),
    ("Spine1", "Spine", (0, 1.15, 0)),
    ("Chest", "Spine1", (0, 1.25, .005)),
    ("Neck", "Chest", (0, 1.49, -.03)),
    ("Head", "Neck", (0, 1.58, 0)),
    ("HeadTop_End", "Head", (0, 1.79, .01)),
]
for side, s in (("Left", 1), ("Right", -1)):
    JOINTS += [
        (side + "Shoulder", "Chest", (s * .03, 1.45, .02)),
        (side + "Arm", side + "Shoulder", (s * .18, 1.44, -.02)),
        (side + "ForeArm", side + "Arm", (s * .25, 1.16, -.03)),
        (side + "Hand", side + "ForeArm", (s * .31, .91, 0)),
        (side + "HandMiddle1", side + "Hand", (s * .345, .74, .02)),
        (side + "UpLeg", "Hips", (s * .09, .94, 0)),
        (side + "Leg", side + "UpLeg", (s * .095, .51, .01)),
        (side + "Foot", side + "Leg", (s * .10, .085, -.02)),
        (side + "ToeBase", side + "Foot", (s * .11, .03, .10)),
        (side + "Tip_End", side + "ToeBase", (s * .115, .02, .18)),
    ]
POSITION = {name: p for name, _, p in JOINTS}

vertices, faces, owners = [], [], []


def add(a, b): return tuple(x + y for x, y in zip(a, b))
def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def mul(a, k): return tuple(x * k for x in a)
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])
def unit(a):
    length = math.sqrt(dot(a, a))
    return mul(a, 1 / length) if length > 1e-9 else (0, 1, 0)


def frame(axis):
    axis = unit(axis)
    side = unit(cross((0, 0, 1) if abs(axis[2]) < .9 else (1, 0, 0), axis))
    return side, cross(axis, side)


def grid(bone, rings, around, first, last):
    """Closed surface: pole, rings of points, pole. Rings turn counter-clockwise
    when seen from the last pole."""
    start = len(vertices)
    for p in [first] + [p for ring in rings for p in ring] + [last]:
        vertices.append(p)
        owners.append(bone)
    at = lambda r, k: start + 1 + r * around + k % around
    end = start + 1 + len(rings) * around
    for k in range(around):
        faces.append((start, at(0, k + 1), at(0, k)))
        faces.append((end, at(len(rings) - 1, k), at(len(rings) - 1, k + 1)))
        for r in range(len(rings) - 1):
            faces.append((at(r, k), at(r, k + 1), at(r + 1, k + 1), at(r + 1, k)))


def sweep(bone, points, radii, around=8, flat=1.0, up=None):
    """Tube through points; flat < 1 squashes the section across `up`."""
    rings = []
    for i, p in enumerate(points):
        axis = sub(points[min(i + 1, len(points) - 1)], points[max(i - 1, 0)])
        if up:
            v = unit(sub(up, mul(unit(axis), dot(up, unit(axis)))))
            u = cross(v, unit(axis))
        else:
            u, v = frame(axis)
        rings.append([add(p, add(mul(u, radii[i] * flat * math.cos(2 * math.pi * k / around)),
                                 mul(v, radii[i] * math.sin(2 * math.pi * k / around)))) for k in range(around)])
    cap0 = add(points[0], mul(unit(sub(points[0], points[1])), radii[0] * .5))
    cap1 = add(points[-1], mul(unit(sub(points[-1], points[-2])), radii[-1] * .5))
    grid(bone, rings, around, cap0, cap1)


def bone_shaft(bone, a, b, shaft, end0, end1, around=8):
    """Long bone: knobbed ends and a slim shaft."""
    steps = [(0, end0 * .75), (.035, end0), (.09, end0 * .85), (.18, shaft * 1.1), (.5, shaft * .92),
             (.82, shaft * 1.1), (.91, end1 * .85), (.965, end1), (1, end1 * .75)]
    sweep(bone, [add(a, mul(sub(b, a), t)) for t, _ in steps], [r for _, r in steps], around)


def ellipsoid(bone, center, size, axis=(0, 1, 0), up=None, around=10, stacks=6, shape=None):
    """size = radii across (u, axis, v); shape can move each point of the unit sphere."""
    axis = unit(axis)
    if up:
        v = unit(sub(up, mul(axis, dot(up, axis))))
        u = cross(axis, v)
    else:
        u, v = ((1, 0, 0), (0, 0, 1)) if axis == (0, 1, 0) else frame(axis)
    # grid() expects u x v to follow the axis.
    if dot(cross(u, v), axis) < 0:
        u = mul(u, -1)

    def point(theta, phi):
        d = (math.sin(theta) * math.cos(phi), -math.cos(theta), math.sin(theta) * math.sin(phi))
        if shape:
            d = shape(d, u[0] * d[0] + v[0] * d[2], u[2] * d[0] + v[2] * d[2])
        return add(center, add(mul(u, d[0] * size[0]), add(mul(axis, d[1] * size[1]), mul(v, d[2] * size[2]))))

    rings = [[point(math.pi * i / stacks, 2 * math.pi * k / around) for k in range(around)]
             for i in range(1, stacks)]
    grid(bone, rings, around, point(0, 0), point(math.pi, 0))


def spine():
    def center(y):  # lumbar curve, thoracic curve, neck
        return -.03 - .03 * math.sin((y - 1.05) / .45 * math.pi) + (max(0, y - 1.47) * .25)
    count, low, high = 19, 1.045, 1.565
    for i in range(count):
        y = low + (high - low) * i / (count - 1)
        r = .027 - .012 * i / (count - 1)
        bone = ("Spine" if y < 1.11 else "Spine1" if y < 1.20 else "Chest" if y < 1.47 else "Neck")
        z = center(y)
        sweep(bone, [(0, y - .009, z), (0, y - .006, z), (0, y, z), (0, y + .006, z), (0, y + .009, z)],
              [r * .9, r, r * .82, r, r * .9], 8)
        sweep(bone, [(0, y, z - r * .8), (0, y - .008, z - r * 1.8), (0, y - .016, z - r * 2.5)],
              [.007, .006, .004], 5)
        sweep(bone, [(-r * 1.9, y, z - r), (0, y, z - r * .8), (r * 1.9, y, z - r)], [.004, .007, .004], 5)


def ribs():
    for i in range(10):
        t = i / 9
        y = 1.445 - .25 * t
        width = .075 + .056 * math.sin(min(1, t * 1.35) * math.pi / 2) - .012 * max(0, t - .7)
        depth = .062 + .038 * math.sin(min(1, t * 1.3) * math.pi / 2)
        drop = .035 + .035 * t
        reach = math.pi * (.97 if i < 7 else .82 - .1 * (i - 7))  # the lowest ribs stop at the side
        for s in (1, -1):
            points, radii = [], []
            for k in range(13):
                a = .12 + (reach - .12) * k / 12
                points.append((s * width * math.sin(a), y - drop * (1 - math.cos(a)) / 2 + .012 * math.sin(a),
                               .012 - depth * math.cos(a)))
                radii.append(.0075 if 0 < k < 12 else .006)
            sweep("Chest", points, radii, 5)
    sweep("Chest", [(0, 1.44, .068), (0, 1.41, .078), (0, 1.36, .092), (0, 1.29, .105), (0, 1.255, .106)],
          [.022, .024, .016, .017, .007], 8, .4, (1, 0, 0))


def pelvis():
    ellipsoid("Hips", (0, 1.0, -.055), (.042, .058, .018), (0, 1, -.25), (0, 0, 1))
    sweep("Hips", [(0, .95, -.062), (0, .925, -.055), (0, .905, -.04)], [.013, .009, .004], 6)
    for s in (1, -1):
        ellipsoid("Hips", (s * .088, 1.015, -.012), (.011, .062, .068), (s * .38, 1, 0), (s * -.25, .1, 1), 12, 8)
        sweep("Hips", [(s * .035, 1.02, -.055), (s * .085, 1.068, -.05), (s * .118, 1.072, 0), (s * .112, 1.045, .045)],
              [.009, .010, .011, .010], 6)
        ellipsoid("Hips", (s * .078, .945, .004), (.027, .03, .027))
        sweep("Hips", [(s * .075, .955, .03), (s * .04, .945, .055), (s * .006, .935, .055)], [.012, .010, .012], 6)
        sweep("Hips", [(s * .012, .925, .05), (s * .035, .895, .02), (s * .055, .885, -.02), (s * .07, .92, -.025)],
              [.009, .009, .013, .013], 6)


def skull():
    def shape(d, x, z):
        x, y = d[0], d[1]
        k = 1.0
        if z > 0:  # flatter face, hollow eye sockets, nasal opening and cheekbones
            k -= .10 * z * z * (1 - max(0, y))
            for s in (1, -1):
                k -= .36 * math.exp(-(((x - s * .40) / .17) ** 2 + ((y + .18) / .17) ** 2) ** 1.5)
                k += .09 * math.exp(-((x - s * .62) / .2) ** 2 - ((y + .48) / .12) ** 2)
                k += .05 * math.exp(-((x - s * .38) / .3) ** 2 - ((y - .08) / .08) ** 2)
            k -= .22 * math.exp(-((x / .10) ** 2 + ((y + .50) / .13) ** 2) ** 1.5)
            k += .05 * math.exp(-(x / .07) ** 2 - ((y + .24) / .09) ** 2)
        narrow = 1 - .26 * max(0, -y) ** 1.2
        back = 1 if z > 0 else 1 - .22 * max(0, -y)
        return (x * k * narrow, y * (k if y > -.6 else 1), d[2] * k * back)
    ellipsoid("Head", (0, 1.700, .008), (.073, .100, .094), (0, 1, 0), None, 56, 36, shape)
    sweep("Head", [(0, 1.650, .060), (0, 1.632, .070), (0, 1.618, .077), (0, 1.612, .077)], [.030, .032, .030, .027], 12, .5, (1, 0, 0))
    jaw = [(s * x, y, z) for s, x, y, z in
           [(1, .053, 1.668, .000), (1, .054, 1.625, .006), (1, .048, 1.588, .028), (1, .026, 1.573, .074)]]
    jaw = jaw + [(0, 1.571, .084)] + [(-x, y, z) for x, y, z in reversed(jaw)]
    sweep("Head", jaw, [.007, .010, .012, .013, .014, .013, .012, .010, .007], 8, .7, (0, 1, 0))
    for row, y in ((1, 1.606), (-1, 1.592)):
        for i in range(10):
            a = math.radians(-58 + 116 * i / 9)
            x, z = .033 * math.sin(a), .052 + .038 * math.cos(a)
            sweep("Head", [(x, y + row * .009, z), (x, y + row * .002, z), (x, y - row * .005, z)],
                  [.0036, .0042, .0034], 5)
    for s in (1, -1):  # cheekbone arches
        sweep("Head", [(s * .034, 1.652, .070), (s * .054, 1.652, .054), (s * .063, 1.660, .022), (s * .058, 1.668, -.006)],
              [.010, .008, .005, .005], 6)


def limbs():
    for side, s in (("Left", 1), ("Right", -1)):
        p = lambda name: POSITION[side + name]
        m = lambda x, y, z: (s * x, y, z)
        # shoulder girdle
        sweep(side + "Shoulder", [m(.022, 1.443, .058), m(.07, 1.462, .055), m(.12, 1.468, .025), m(.172, 1.468, -.015)],
              [.013, .009, .008, .011], 7)
        ellipsoid(side + "Shoulder", m(.108, 1.375, -.092), (.040, .075, .007), m(.22, 1, .1), m(.35, 0, 1), 10, 8,
                  lambda d, x, z: (d[0] * (.62 + .55 * d[1]), d[1], d[2]))
        sweep(side + "Shoulder", [m(.072, 1.418, -.102), m(.125, 1.445, -.088), m(.172, 1.462, -.035)], [.007, .009, .011], 6)
        # arm
        arm, elbow, wrist, tip = p("Arm"), p("ForeArm"), p("Hand"), p("HandMiddle1")
        ellipsoid(side + "Arm", arm, (.025, .025, .025))
        bone_shaft(side + "Arm", add(arm, m(.004, -.012, 0)), elbow, .0115, .020, .023)
        bone_shaft(side + "ForeArm", add(elbow, m(.012, -.014, .004)), add(wrist, m(.013, .008, .006)), .008, .012, .016, 7)
        bone_shaft(side + "ForeArm", add(elbow, m(-.008, .010, -.010)), add(wrist, m(-.014, .010, -.004)), .008, .016, .009, 7)
        # hand
        down = unit(sub(tip, wrist))
        for j in range(4):
            for row in range(2):
                ellipsoid(side + "Hand", add(wrist, add(mul(down, .008 + .014 * row), (0, 0, -.021 + .014 * j))),
                          (.0075, .0085, .008), (0, 1, 0), None, 6, 4)
        for j, length in enumerate((.150, .168, .158, .128)):
            z = .024 - .016 * j
            fan = unit(add(down, (0, 0, z * 2.2)))
            base = add(wrist, add(mul(down, .026), (0, 0, z)))
            joints = [base, add(base, mul(fan, length * .42)), add(base, mul(fan, length * .68)),
                      add(base, mul(fan, length * .86)), add(base, mul(fan, length))]
            for k in range(4):
                r = .0066 - .0009 * k
                gap = mul(unit(sub(joints[k + 1], joints[k])), .0015)
                a, b = add(joints[k], gap), sub(joints[k + 1], gap)
                sweep(side + "Hand", [a, add(a, mul(sub(b, a), .5)), b], [r, r * .68, r * .95], 6)
        thumb = [add(wrist, add(mul(down, .016), (0, 0, .026))), add(wrist, add(mul(down, .050), (0, 0, .046))),
                 add(wrist, add(mul(down, .082), (0, 0, .053))), add(wrist, add(mul(down, .106), (0, 0, .055)))]
        for a, b in zip(thumb, thumb[1:]):
            sweep(side + "Hand", [a, mul(add(a, b), .5), b], [.0075, .0052, .0068], 6)
        # leg
        hip, knee, ankle, ball, toe = p("UpLeg"), p("Leg"), p("Foot"), p("ToeBase"), p("Tip_End")
        ellipsoid(side + "UpLeg", hip, (.024, .024, .024))
        sweep(side + "UpLeg", [hip, m(.115, .925, -.002), m(.142, .905, -.004)], [.015, .014, .020], 7)
        bone_shaft(side + "UpLeg", m(.142, .918, -.004), add(knee, (0, .018, 0)), .0145, .021, .033)
        ellipsoid(side + "Leg", add(knee, (0, .008, .037)), (.021, .024, .011))
        bone_shaft(side + "Leg", add(knee, (0, -.014, 0)), add(ankle, (0, .012, 0)), .0125, .033, .022)
        bone_shaft(side + "Leg", add(knee, m(.033, -.045, -.018)), add(ankle, m(.027, -.006, -.006)), .0065, .011, .012, 6)
        # foot
        ellipsoid(side + "Foot", add(ankle, (0, -.018, .006)), (.021, .018, .028))
        ellipsoid(side + "Foot", add(ankle, (0, -.050, -.038)), (.020, .026, .040), (0, 1, .35), (0, 0, 1))
        ellipsoid(side + "Foot", add(ankle, (0, -.036, .035)), (.029, .018, .026))
        for j in range(5):
            x = (j - 2) * .0165
            size = 1.35 if j == 0 else 1
            start = add(ankle, m(x * .62, -.042 - .002 * j, .050))
            joint = m(.11 + x, .020, .108 - .006 * j)
            sweep(side + "Foot", [start, mul(add(start, joint), .5), joint], [.008 * size, .0055 * size, .0075 * size], 6)
            end = m(.115 + x * 1.08, .013, .188 - .011 * j - (.0 if j else .004))
            middle = add(joint, mul(sub(end, joint), .58))
            sweep(side + "ToeBase", [add(joint, (0, 0, .003)), middle], [.0070 * size, .0058 * size], 6)
            sweep(side + "ToeBase", [add(middle, (0, 0, .003)), end], [.0060 * size, .0050 * size], 6)


def normals():
    result = [(0, 0, 0)] * len(vertices)
    for face in faces:
        for k in range(1, len(face) - 1):
            a, b, c = (vertices[face[i]] for i in (0, k, k + 1))
            n = cross(sub(b, a), sub(c, a))
            for i in (face[0], face[k], face[k + 1]):
                result[i] = add(result[i], n)
    return [unit(n) for n in result]


def number(value):
    text = f"{value:.5f}".rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


def array(name, values, indent):
    values = list(values)
    lines = [f"{indent}{name}: *{len(values)} {{", f"{indent}\ta: "]
    lines[-1] += ",\n".join(",".join(map(str, values[i:i + 60])) for i in range(0, len(values), 60))
    return "\n".join(lines + [f"{indent}}}"])


def matrix(position):
    return ["1", "0", "0", "0", "0", "1", "0", "0", "0", "0", "1", "0", *map(number, position), "1"]


def write(path):
    ids = {name: 1000 + i for i, (name, _, _) in enumerate(JOINTS)}
    index = []
    for face in faces:
        index += [*face[:-1], -face[-1] - 1]
    out = ["""; FBX 7.4.0 project file
; Generated by tools/Assets/GenerateRagdollSkeleton.py
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7400
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",1
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",2
		P: "FrontAxisSign", "int", "Integer", "",1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",100
	}
}
Objects:  {
	Geometry: 100, "Geometry::Skeleton", "Mesh" {"""]
    out.append(array("Vertices", (number(c) for p in vertices for c in p), "\t\t"))
    out.append(array("PolygonVertexIndex", index, "\t\t"))
    out.append("\t\tGeometryVersion: 124\n\t\tLayerElementNormal: 0 {\n\t\t\tVersion: 101\n\t\t\tName: \"\"\n"
               "\t\t\tMappingInformationType: \"ByVertice\"\n\t\t\tReferenceInformationType: \"Direct\"")
    out.append(array("Normals", (number(c) for n in normals() for c in n), "\t\t\t"))
    out.append("\t\t}\n\t\tLayerElementUV: 0 {\n\t\t\tVersion: 101\n\t\t\tName: \"UV\"\n"
               "\t\t\tMappingInformationType: \"ByVertice\"\n\t\t\tReferenceInformationType: \"Direct\"")
    out.append(array("UV", (number(c) for x, y, z in vertices for c in (x + z, y)), "\t\t\t"))
    out.append("""\t\t}
		Layer: 0 {
			Version: 100
			LayerElement:  {
				Type: "LayerElementNormal"
				TypedIndex: 0
			}
			LayerElement:  {
				Type: "LayerElementUV"
				TypedIndex: 0
			}
		}
	}
	Model: 200, "Model::SkeletonMesh", "Mesh" {
		Version: 232
	}
	Deformer: 300, "Deformer::Skin", "Skin" {
		Version: 101
		Link_DeformAcuracy: 50
	}""")
    links = ['\tC: "OO",200,0', '\tC: "OO",100,200', '\tC: "OO",300,100']
    for name, parent, position in JOINTS:
        node = ids[name]
        local = sub(position, POSITION[parent]) if parent else position
        out.append(f"""	NodeAttribute: {node + 2000}, "NodeAttribute::{name}", "LimbNode" {{
		TypeFlags: "Skeleton"
	}}
	Model: {node}, "Model::{name}", "LimbNode" {{
		Version: 232
		Properties70:  {{
			P: "Lcl Translation", "Lcl Translation", "", "A",{",".join(map(number, local))}
		}}
	}}""")
        links += [f'\tC: "OO",{node},{ids[parent] if parent else 0}', f'\tC: "OO",{node + 2000},{node}']
        owned = [i for i, owner in enumerate(owners) if owner == name]
        out.append(f"\tDeformer: {node + 1000}, \"SubDeformer::{name}\", \"Cluster\" {{\n\t\tVersion: 100\n\t\tUserData: \"\", \"\"")
        if owned:
            out.append(array("Indexes", owned, "\t\t"))
            out.append(array("Weights", ["1"] * len(owned), "\t\t"))
        out.append(array("Transform", matrix(mul(position, -1)), "\t\t"))
        out.append(array("TransformLink", matrix(position), "\t\t") + "\n\t}")
        links += [f'\tC: "OO",{node + 1000},300', f'\tC: "OO",{node},{node + 1000}']
    out.append("}\nConnections:  {\n" + "\n".join(links) + "\n}\n")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(out), encoding="ascii", newline="\n")
    triangles = sum(len(f) - 2 for f in faces)
    top, bottom = max(p[1] for p in vertices), min(p[1] for p in vertices)
    print(f"{path}: {len(vertices)} vertices, {triangles} triangles, {len(JOINTS)} joints, height {bottom:.3f}..{top:.3f} m")


if __name__ == "__main__":
    default = pathlib.Path(__file__).resolve().parents[2] / "src/Content/Characters/RagdollSkeleton/RagdollSkeleton.fbx"
    spine()
    ribs()
    pelvis()
    skull()
    limbs()
    write(pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else default)
