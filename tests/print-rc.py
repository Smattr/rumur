#!/usr/bin/env python3

"""
tester for `rumur --print-rc`

Typically you want to run this with `-s --verbose` to spot anything odd. In
contrast to other Rumur scripts, this one assumes Python ≥ 3.10.
"""

import os
import shutil
import subprocess
import platform
from pathlib import Path

import pexpect
import pytest


@pytest.fixture(scope="module")
def install(tmp_path_factory: pytest.TempPathFactory):
    """
    build and provide an installed Rumur

    Args:
        tmp_path_factory: A way to make managed temporary directories

    Yields:
        Root of a Rumur installation
    """

    # a temporary location to install into
    prefix = tmp_path_factory.mktemp("install")

    # build and install into that path
    source = Path(__file__).absolute().parents[1]
    build = tmp_path_factory.mktemp("build")
    d = f"-DCMAKE_INSTALL_PREFIX={prefix}"
    subprocess.run(["cmake", d, "-S", source, "-B", build], check=True)
    subprocess.run(["cmake", "--build", build], check=True)
    subprocess.run(["cmake", "--build", build, "--target", "install"], check=True)

    yield prefix


@pytest.mark.parametrize("shell", ("bash", "csh", "dash", "tcsh", "zsh"))
@pytest.mark.parametrize("CPLUS_INCLUDE_PATH", (None, "foo"))
@pytest.mark.parametrize("LIBRARY_PATH", (None, "bar"))
@pytest.mark.parametrize("LD_LIBRARY_PATH", (None, "baz"))
def test_print_rc(
    shell: str,
    install: Path,
    CPLUS_INCLUDE_PATH: None | str,
    LIBRARY_PATH: None | str,
    LD_LIBRARY_PATH: None | str,
    tmp_path: Path,
):
    """
    does `rumur --print-rc` generate a working shell snippet?

    Args:
        shell: Shell to test
        install: Root of a Rumur installation
        CPLUS_INCLUDE_PATH: optional value to set $CPLUS_INCLUDE_PATH
        LIBRARY_PATH: optional value to set $LIBRARY_PATH
        LD_LIBRARY_PATH: optional value to set $LD_LIBRARY_PATH/$DYLD_LIBRARY_PATH
        tmp_path: Managed scratch space
    """

    if shutil.which(shell) is None:
        pytest.skip(f"{shell} not available")

    # locate `rumur`
    rumur = install / "bin/rumur"
    assert rumur.exists(), "installed `rumur` not found"
    assert shutil.which("rumur") != str(
        rumur
    ), "installed `rumur` is default Rumur, so test will not validate what it aims to"

    # generate an RC file
    rcfile = tmp_path / "rcfile"
    with open(rcfile, "wt", encoding="utf-8") as rc:
        subprocess.run([rumur, "--print-rc"], stdout=rc, check=True)

    # suppress loading of any shell user configuration
    args = []
    if shell == "bash":
        args += ["--norc"]
    if shell == "zsh":
        args += ["--no-rcs"]

    env = os.environ.copy()
    if CPLUS_INCLUDE_PATH is not None:
        # create a dummy include hierarchy to catch mistakes that cause a preset
        # $CPLUS_INCLUDE_PATH to take precedence over the one we set
        cplus_include_path = tmp_path / CPLUS_INCLUDE_PATH
        (cplus_include_path / "rumur").mkdir(parents=True)
        rumur_h = cplus_include_path / "rumur/rumur.h"
        rumur_h.write_text(
            '#error "wrong CPLUS_INCLUDE_PATH precedence"\n', encoding="utf-8"
        )
        env["CPLUS_INCLUDE_PATH"] = str(cplus_include_path)
    elif "CPLUS_INCLUDE_PATH" in env:
        del env["CPLUS_INCLUDE_PATH"]
    if LIBRARY_PATH is not None:
        # create a dummy library to catch mistakes that cause a preset
        # $LIBRARY_PATH to take precedence over the one we set
        library_path = tmp_path / LIBRARY_PATH
        library_path.mkdir()
        if platform.system() == "Darwin":
            (library_path / "librumur.dylib").touch()
        else:
            (library_path / "librumur.so").touch()
        env["LIBRARY_PATH"] = str(library_path)
    elif "LIBRARY_PATH" in env:
        del env["LIBRARY_PATH"]
    if LD_LIBRARY_PATH is not None:
        # create a dummy library to catch mistakes that cause a preset
        # $LD_LIBRARY_PATH to take precedence over the one we set
        ld_library_path = tmp_path / LD_LIBRARY_PATH
        ld_library_path.mkdir()
        if platform.system() == "Darwin":
            (ld_library_path / "librumur.dylib").touch()
            env["DYLD_LIBRARY_PATH"] = str(ld_library_path)
        else:
            (ld_library_path / "librumur.so").touch()
            env["LD_LIBRARY_PATH"] = str(ld_library_path)
    elif "LD_LIBRARY_PATH" in env:
        del env["LD_LIBRARY_PATH"]
    elif "DYLD_LIBRARY_PATH" in env:
        del env["DYLD_LIBRARY_PATH"]

    # the shell should not already be configured with our installed Rumur
    p = subprocess.run(
        [shell] + args + ["-c", "which rumur"],
        stdout=subprocess.PIPE,
        check=False,
        text=True,
        env=env,
    )
    assert p.returncode != 0 or p.stdout.strip() != str(
        rumur
    ), "installed `rumur` is already known by this shell"

    # we should be able to source the RC file without error
    if shell == "dash":
        source = f'. "{rcfile}"'
    else:
        source = f'source "{rcfile}"'
    subprocess.run([shell] + args + ["-c", source], check=True, env=env)

    # now we are ready to confirm the RC file actually configures what we expect

    # set a recognisable prompt we can `expect`
    env["PS1"] = "<PROMPT> "
    if "RPROMPT" in env:
        del env["RPROMPT"]

    sh = pexpect.spawn(shell, args, timeout=5, env=env)
    if shell in ("csh", "tcsh"):
        sh.sendline("set prompt='<PROMPT> '")
    sh.expect("<PROMPT> ")

    # configure our installed Rumur
    sh.sendline(source)
    sh.expect("<PROMPT> ")

    # can we now find `rumur`?
    sh.sendline("which rumur")
    sh.expect(str(rumur))
    sh.expect("<PROMPT> ")

    # can we find other Rumur tools?
    sh.sendline("which murphi2c")
    sh.expect(str(install / "bin/murphi2c"))
    sh.expect("<PROMPT> ")

    # can we compile a program using librumur?
    program = (
        "#include <rumur/rumur.h>\nint main(void) { return rumur_get_version() == 0; }"
    )
    cc_src = tmp_path / "main.cc"
    cc_src.write_text(program, encoding="utf-8")
    cxx = os.environ.get("CXX", shutil.which("c++"))
    assert cxx is not None, "C++ compiler not found"
    a_out = tmp_path / "a.out"
    sh.sendline(f"{cxx} -std=c++11 {cc_src} -o {a_out} -lrumur && echo OK")
    sh.expect("OK")
    sh.expect("<PROMPT> ")

    # can we run this program?
    sh.sendline(f"{a_out} && echo OK")
    sh.expect("OK")
    sh.expect("<PROMPT> ")

    sh.sendeof()
    sh.wait()
