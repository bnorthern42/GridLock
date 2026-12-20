"""Qt6 moc helper macros for GridLock Bazel targets."""

load("@rules_cc//cc:defs.bzl", "cc_library")

_FIND_MOC = (
    'MOC_BIN=""; for p in $$(command -v moc 2>/dev/null || true) ' +
    '$$(command -v moc-qt6 2>/dev/null || true) ' +
    '/usr/lib64/qt6/libexec/moc /usr/lib/qt6/libexec/moc; ' +
    'do if [ -x "$$p" ]; then MOC_BIN="$$p"; break; fi; done; ' +
    'test -n "$$MOC_BIN"'
)

def qt_moc_group(name, headers):
    outs = ["moc_" + name + "_" + h.replace("/", "_").replace(".hpp", ".cpp") for h in headers]
    cmds = [_FIND_MOC]
    for h, out in zip(headers, outs):
        cmds.append('"$$MOC_BIN" -Isrc -Iinclude $(location ' + h + ') -o $(location ' + out + ')')
    native.genrule(
        name = name,
        srcs = headers,
        outs = outs,
        cmd = " && ".join(cmds),
    )

def qt_moc_cpp(name, src):
    base = src.split("/")[-1].replace(".cpp", ".moc")
    gen_name = name + "_gen"
    native.genrule(
        name = gen_name,
        srcs = [src],
        outs = [base],
        cmd = " && ".join([
            _FIND_MOC,
            '"$$MOC_BIN" -Isrc -Iinclude $(location ' + src + ') -o $@',
        ]),
    )
    cc_library(
        name = name,
        textual_hdrs = [":" + gen_name],
    )

def qt_moc_cpp_group(name, srcs):
    outs = [s.split("/")[-1].replace(".cpp", ".moc") for s in srcs]
    gen_name = name + "_gen"
    cmds = [_FIND_MOC]
    for s, out in zip(srcs, outs):
        cmds.append('"$$MOC_BIN" -Isrc -Iinclude $(location ' + s + ') -o $(location ' + out + ')')
    native.genrule(
        name = gen_name,
        srcs = srcs,
        outs = outs,
        cmd = " && ".join(cmds),
    )
    cc_library(
        name = name,
        textual_hdrs = [":" + gen_name],
    )
