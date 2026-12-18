Stutter Fix
===========

Unofficial fork of OBS Studio 33.0.3.

This Windows x64 test build explores ways to reduce stutter in Game Capture.
It adds optional frame buffering, changes Direct3D 11 preview timing, and
provides extra Intel Quick Sync H.264 settings and local diagnostics.
This fork is independent of the OBS Project.

- `Download Stutter Fix 33.0.3 R5.14 and view the test settings <https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/releases/tag/pacing-r5.14>`_
- `Browse the source used for R5.14 <https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/tree/pacing-r5.14>`_
- `Check recordings for repeated frames with FrameCheck <https://github.com/fakkuyuu/OBS-Studio-Stutter-Fix/releases/tag/framecheck-v2.1>`_

Extract the portable ZIP into a new writable folder and run ``bin/64bit/obs64.exe``.
In Game Capture properties, enable **Buffer game frames** and leave
**Use game presentation timestamps** off for the first test.
Buffering adds video delay. Local diagnostic CSV files can grow over time.

Upstream project
----------------

The links and contribution guidelines below are for the original
`OBS Studio project <https://obsproject.com>`_.

.. image:: https://github.com/obsproject/obs-studio/actions/workflows/push.yaml/badge.svg?branch=master
   :alt: OBS Studio Build Status - GitHub Actions
   :target: https://github.com/obsproject/obs-studio/actions/workflows/push.yaml?query=branch%3Amaster

.. image:: https://badges.crowdin.net/obs-studio/localized.svg
   :alt: OBS Studio Translation Project Progress
   :target: https://crowdin.com/project/obs-studio

.. image:: https://img.shields.io/discord/348973006581923840.svg?label=&logo=discord&logoColor=ffffff&color=7389D8&labelColor=6A7EC2
   :alt: OBS Studio Discord Server
   :target: https://obsproject.com/discord

What is OBS Studio?
~~~~~~~~~~~~~~~~~~~

OBS Studio is software designed for capturing, compositing, encoding,
recording, and streaming video content, efficiently.

It's distributed under the GNU General Public License v2 (or any later
version) - see the accompanying COPYING file for more details.

Quick Links
~~~~~~~~~~~

- Website: https://obsproject.com

- Help/Documentation/Guides: https://github.com/obsproject/obs-studio/wiki

- Forums: https://obsproject.com/forum/

- Build Instructions: https://github.com/obsproject/obs-studio/wiki/Install-Instructions

- Developer/API Documentation: https://obsproject.com/docs

- Donating/backing/sponsoring: https://obsproject.com/contribute

- Bug Tracker: https://github.com/obsproject/obs-studio/issues

Contributing
~~~~~~~~~~~~

- If you would like to help fund or sponsor the project, you can do so
  via `Patreon <https://www.patreon.com/obsproject>`_, `OpenCollective
  <https://opencollective.com/obsproject>`_, or `PayPal
  <https://www.paypal.me/obsproject>`_.  See our `contribute page
  <https://obsproject.com/contribute>`_ for more information.

- If you wish to contribute code to the project, please make sure to
  read the coding and commit guidelines:
  https://github.com/obsproject/obs-studio/blob/master/CONTRIBUTING.md
  
- Code for the project follows the code style guidelines, located
  here: https://github.com/obsproject/obs-studio/blob/master/CODESTYLE.md

- Developer/API documentation can be found here:
  https://obsproject.com/docs

- If you wish to contribute translations, do not submit pull requests.
  Instead, please use Crowdin.  For more information read this page:
  https://obsproject.com/wiki/How-To-Contribute-Translations-For-OBS

- Contributors to OBS Studio and related repositories are expected to
  follow our Code of Conduct, which can be read here:
  https://github.com/obsproject/obs-studio/blob/master/COC.rst

- Other ways to contribute are by helping people out with support on
  our forums or in our community chat.  Please limit support to topics
  you fully understand -- bad advice is worse than no advice.  When it
  comes to something that you don't fully know or understand, please
  defer to the official help or official channels.


SAST Tools
~~~~~~~~~~

`PVS-Studio <https://pvs-studio.com/pvs-studio/?utm_source=website&utm_medium=github&utm_campaign=open_source>`_ - static analyzer for C, C++, C#, and Java code.
