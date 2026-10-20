"""Madoverse Studio (SPEC 5.0, 7.1, 7.2): the import path of phase 1.

Turns a video or photo the user may use into a D2 scene pack without any external service:
survey (I1), segment selection (I2), normalisation (I3), field of view and facing (I4), depth,
layers, fill and extrapolation (I5, I6), pack, check and preview (I7). Jobs are a persisted state
machine (SPEC 2.3); the Window relays the control page's requests to the Studio API.

Standard library only; the media work is done by the madoverse-import and madoverse-window tools.
"""

VERSION = "0.6.0-m6"
