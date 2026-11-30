"""prompter_proto: a small Python stopgap for scripted live agent chats through herdr.

Ported from the T-071 driver that passed gate review round 17. It is not the
herdr-prompter engine; see the README for status and scope.
"""
from .codex_reader import CODEX_VERSION_CHECKED

__all__ = ["CODEX_VERSION_CHECKED"]
__version__ = "0.1.0"
