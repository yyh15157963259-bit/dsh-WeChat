#!/usr/bin/env python3
"""Static release check for the public Moments source overlay."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src"

REQUIRED = {
    "native_sns_candidate.cpp",
    "native_sns_candidate.h",
    "native_sns_config.h",
    "native_sns_text_http.h",
    "native_sns_comments_api.h",
    "native_sns_comments_http.h",
    "native_sns_comments_impl.h",
    "native_sns_likes_http.h",
    "native_sns_images_api.h",
    "native_sns_images_http.h",
    "native_sns_images_impl.h",
    "native_sns_image_publish_api.h",
    "native_sns_image_publish_http.h",
    "native_sns_image_publish_impl.h",
    "native_sns_emoji_material_api.h",
    "native_sns_emoji_material_http.h",
    "native_sns_emoji_material_impl.h",
    "sns_wire.h",
    "sns_comment_request_wire.h",
    "sns_comment_snapshot.h",
    "sns_comment_receipt.h",
    "sns_comment_sync_journal.h",
    "sns_comment_sync_receipt.h",
    "sns_like_wire.h",
    "sns_like_snapshot.h",
    "sns_image_upload_evidence.h",
    "sns_image_post_binding.h",
    "sns_image_post_journal.h",
    "sns_image_post_response.h",
    "sns_image_post_xml.h",
    "sns_emoji_material_store.h",
}

ROUTES = {
    "/SnsNativeText/prepare",
    "/SnsNativeText/submit",
    "/SnsNativeText/",
    "/WeChatAgent/Sns/comments/read",
    "/WeChatAgent/Sns/comments/reply",
    "/WeChatAgent/Sns/comments/create",
    "/WeChatAgent/Sns/comments/result",
    "/WeChatAgent/Sns/likes/status",
    "/WeChatAgent/Sns/likes/create",
    "/WeChatAgent/Sns/likes/result",
    "/WeChatAgent/Sns/images/prepare",
    "/WeChatAgent/Sns/images/upload",
    "/WeChatAgent/Sns/images/upload-result",
    "/WeChatAgent/Sns/images/publish",
    "/WeChatAgent/Sns/images/result",
    "/WeChatAgent/Sns/emoji/resolve",
    "/WeChatAgent/Sns/emoji/resolve-result",
    "/WeChatAgent/Sns/emoji/bind-original",
}

ACCOUNT_LITERAL = re.compile(r"wxid_[A-Za-z0-9_]{12,}")
ABSOLUTE_USER_PATH = re.compile(r"[A-Za-z]:\\\\Users\\\\[^\\\s]+", re.I)
BEARER_VALUE = re.compile(r"Bearer\s+[A-Za-z0-9._-]{20,}", re.I)


def main() -> int:
    errors: list[str] = []
    files = sorted(SOURCE.glob("*"))
    names = {path.name for path in files if path.is_file()}
    missing = sorted(REQUIRED - names)
    if missing:
        errors.append("missing source files: " + ", ".join(missing))

    combined = "\n".join(
        path.read_text(encoding="utf-8-sig", errors="replace")
        for path in files
        if path.suffix.lower() in {".h", ".cpp"}
    )
    for route in sorted(ROUTES):
        if route not in combined:
            errors.append("missing route: " + route)

    checks = {
        "hardcoded account": ACCOUNT_LITERAL,
        "absolute user path": ABSOLUTE_USER_PATH,
        "literal bearer token": BEARER_VALUE,
    }
    for label, pattern in checks.items():
        if pattern.search(combined):
            errors.append("forbidden " + label)

    binaries = [
        str(path.relative_to(ROOT))
        for path in ROOT.rglob("*")
        if path.is_file() and path.suffix.lower() in {".dll", ".exe", ".obj", ".pdb"}
    ]
    if binaries:
        errors.append("binary artifacts present: " + ", ".join(binaries))

    result = {
        "ok": not errors,
        "source_files": len(names),
        "route_markers": len(ROUTES),
        "errors": errors,
    }
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())
