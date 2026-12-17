# rom/

Put **your own** disc image of *Dance Dance Revolution Ultramix 2* (USA, title ID
`4B4E0021`) here. Any name ending in `.iso` works, as long as it is the only one;
`rom/game.iso` is used first. Both plain XISO images and full disc images are read.

The build checks that the disc's `default.xbe` is the one this project was made
from (SHA-1 `168d4144b034d312bc4193378cbb8b8a040ae227`), and stops if it is not.

Everything in this directory except this README is ignored by git. Never commit
or share game images. Then double-click `build-desktop.cmd` in the folder above
(Windows), or run `sh build-desktop.sh` (Linux).
