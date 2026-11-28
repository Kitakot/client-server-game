import argparse
import ctypes as C
import os
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()

    parser.add_argument(
        "--dll",
        type=Path,
        required=True
    )

    parser.add_argument(
        "--private",
        type=Path,
        required=True
    )

    parser.add_argument(
        "--public",
        type=Path,
        required=True
    )

    args = parser.parse_args()

    if args.private.exists() or args.public.exists():
        parser.error(
            "Refusing to overwrite identity files"
        )

    cookie = (
        os.add_dll_directory(
            str(args.dll.resolve().parent)
        )
        if os.name == "nt"
        else None
    )

    try:
        library = C.CDLL(
            str(args.dll.resolve())
        )

        pointer = C.POINTER(C.c_ubyte)

        library.sg_keygen.argtypes = [
            pointer,
            pointer
        ]

        library.sg_keygen.restype = C.c_int

        private = (C.c_ubyte * 32)()
        public = (C.c_ubyte * 32)()

        if library.sg_keygen(private, public) != 1:
            raise RuntimeError(
                "Key generation failed"
            )

        args.private.parent.mkdir(
            parents=True,
            exist_ok=True
        )

        args.public.parent.mkdir(
            parents=True,
            exist_ok=True
        )

        with args.private.open("xb") as file:
            file.write(bytes(private))

        with args.public.open(
            "x",
            encoding="ascii"
        ) as file:
            file.write(
                bytes(public).hex() + "\n"
            )

        C.memset(private, 0, 32)

        print(
            "Public pin:",
            bytes(public).hex()
        )

        print(
            "Restrict private file ACL to the "
            "server account before deployment."
        )
    finally:
        if cookie:
            cookie.close()


if __name__ == "__main__":
    main()