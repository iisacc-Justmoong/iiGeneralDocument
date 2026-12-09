# Dependency notices

The enclosing iiGeneralDocument module is Apache-2.0. All format dependencies below
are open source; full license texts are installed under
`share/licenses/iiGeneralDocument`. Qt is absent from the version-0.4 dependency
graph, including the full document target and its Native provider.

- Dependency: QPDF; Version: 12.3.2; License: Apache-2.0 (upstream notices also include Artistic-2.0); Use: PDF interpretation/transformation
- Dependency: zlib; Version: 1.3.1; License: zlib; Use: PDF/ZIP compression
- Dependency: libjpeg-turbo; Version: 3.2.0; License: IJG, BSD-style, zlib; Use: PDF DCT streams
- Dependency: libzip; Version: 1.11.4; License: BSD-3-Clause; Use: DOCX/ODT ZIP packages
- Dependency: pugixml; Version: 1.16; License: MIT; Use: Private Word XML codec
- Dependency: nlohmann/json; Version: 3.12.0; License: MIT; Use: Private JSON persistence
- Dependency: utf8proc (Native provider); Version: 2.11.3; License: MIT plus Unicode data terms; Use: Author Unicode normalization

QPDF, zlib and libjpeg-turbo release archives and licenses are recorded with
SHA-256 in `third_party/dependencies.json`. DOCX/ODT use pinned libzip commit
`6f8a0cdd24a0dc6cce9dac4a7679da784ab124ea`, or an explicitly requested system
libzip. Its crypto and optional compression/tool backends are disabled in the
pinned build. pugixml/nlohmann single-source files and licenses are recorded in
`third_party/document-dependencies.json`. Native provider dependency hashes and
licenses live under `iiFileProvider/Native/third_party` and are installed with
`iiFileProviderNative`. All private archive symbols are hidden from the SDK ABI.

First-party iiXml/iiHtmlBlock range, declaration, attribute and block-classification
algorithms are provided by the Qt-free iiXmlMarkup component. Their original QObject
bindings/signals/debug logging are excluded. Their historical source paths and original hashes
are recorded in `third_party/first-party-markup-provenance.json`; their Apache-2.0
license is included in `third_party/licenses/first-party-markup/LICENSE`.
The full iiGeneralDocument build requires iiXmlMarkup; the standalone PDF component does not.

The PDF object codec and fixture adapt the iisacc-authored engineering
counterpart. This module's adaptation is Apache-2.0. The counterpart notice
is retained unchanged under the MIT terms in
`third_party/licenses/acrobat-counterpart/LICENSE`. Native SHA-256 adapts the same
first-party standard implementation; the provider module is Apache-2.0 and its
notice remains in the provider's `iisacc-counterpart/LICENSE`. No Adobe proprietary source, binary or extracted
resource is redistributed or required by these implementations.

Legacy `.doc` optionally launches user-installed LibreOffice. LibreOffice is not
linked or bundled with this SDK. Its distribution uses MPL-2.0/LGPL-3.0+ terms:
https://www.libreoffice.org/about-us/licenses/

Primary upstream projects:
https://github.com/qpdf/qpdf,
https://zlib.net/,
https://github.com/libjpeg-turbo/libjpeg-turbo,
https://libzip.org/,
https://pugixml.org/,
https://github.com/nlohmann/json,
https://github.com/JuliaStrings/utf8proc.
