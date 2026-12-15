% FortisNet adaptation, CC BY-SA 4.0. Two-column letter layout, title block, typography, headers and footers changed.
% Derived from googledeepmind.cls v0.4, https://arxiv.org/src/2312.11805v5
% https://creativecommons.org/licenses/by-sa/4.0/
%%%%%%%%%
%
% Basic style file for Google DeepMind open-access papers, internal reports, and unpublished %
% papers.
%
% This class allows for several options depending on the preferences of the authors.
% Use it in the following way, with the full set of option possible:
% \documentclass[11pt, a4paper, twocolumn, logo, address, copyright, nonumbering,
% internal]{googledeepmind}
%
% Options:
%    - 11pt: Sets the normal font size of the text. Can be only 10, 11, 12pt.
%    - a4paper: Paper size. Usually would not adjust.
%    - twocolumn: Makes the paper into two column mode; single column by default.
%    - logo: Adds the Google DeepMind logo to the top left. No logo included if left out.
%    - address: Add a postal address for correspondence to the bottom footer.
%    - copyright: Add a copyright statement to the first page of the paper in the left footnote
%    - nonumbering: Uses unnumbered sections.
%    - internal: for internal only docs that should not be shared externally.
%           Can only use techreportnumber with this option.
%
% Date of Paper
%   The report is by default given the curren date in the top right. If you want to fix the
%   date: add the date to your preamble with your own date as follows:
%   \renewcommand{\today}{1 January 2000}
%
% Confidentiality
%   Change the confidentiality statement for internal docs by adding this in the preable
%   \renewcommand{\internalonly}{Confidential.}
%
% ----------------
% Licence: This template is released under the Creative Commons licence
% Attribution-ShareAlike 4.0 International (CC BY-SA 4.0)
%
%
% Known issues:
%   - Package todonotes does not work in the abstract
%
% Version history:
% v0.4, Sept 2023 - Update to Google DeepMind unit
% v0.31, May 2019 - Allow corresponding authors without internal option
% v0.3, March 2019 - Math font consistency, better handling of optional arguments
% v0.2, January 2019 - Consistency of fonts, margins, additional notes
% v0.1, December 2018 - Initial version for testing
%
% Ongoing Review
%    We review and improve this regularly.
%    Send comments to shakir@
%
%  DeepMind, London, 2019
%
% %%%%%%%%%%%%%%%

\NeedsTeXFormat{LaTeX2e}
\ProvidesClass{fortispreprint} % no versioning; versioning does not work well with arxiv.

%%======== Pckage options and base class ========
\RequirePackage{xifthen}
\newboolean{nonumbering}
\newboolean{logo}
\newboolean{address}
\newboolean{copyright}
\newboolean{internal}
\DeclareOption{nonumbering}{\setboolean{nonumbering}{true}}
\DeclareOption{logo}{\setboolean{logo}{true}}
\DeclareOption{address}{\setboolean{address}{true}}
\DeclareOption{copyright}{\setboolean{copyright}{true}}
\DeclareOption{internal}{\setboolean{internal}{true}}
\DeclareOption*{\PassOptionsToClass{\CurrentOption}{extarticle}}
\ProcessOptions
\LoadClass{extarticle}

%%======== Packages Required ========
% Fonts and language
\AtEndOfClass{\RequirePackage[tracking=smallcaps]{microtype}}
\RequirePackage[utf8]{inputenc}
\RequirePackage[english]{babel}
\RequirePackage{amsthm, amsmath, amsfonts, amssymb}
\RequirePackage{cmap}
\RequirePackage[T1]{fontenc}
\RequirePackage{url}
\RequirePackage[colorlinks=true, allcolors=blue]{hyperref}
\RequirePackage{pifont}
\RequirePackage[dvipsnames]{xcolor}
\RequirePackage{textcomp} % For copyright symbol styling
\RequirePackage[overload]{textcase}
%\RequirePackage{balance}
%% *Graphics, tables and other formatting
\RequirePackage{graphicx}
\RequirePackage{colortbl}
\RequirePackage{booktabs}
\RequirePackage{changepage}
\RequirePackage{enumitem} % For reducing bullet list item separation
\RequirePackage{tabularx}
\RequirePackage{datetime}
% Headers and footers
\RequirePackage{fancyhdr}  % custom headers/footers
\RequirePackage{lastpage}  % Number of pages in the document
% Lists and their spacing
\RequirePackage{enumitem}
\setlist[itemize]{noitemsep}
\setlist[enumerate]{noitemsep}
% Title, Abstract, Bibliography
\RequirePackage[explicit]{titlesec}
\RequirePackage{bibentry}
\RequirePackage{mdframed}
\RequirePackage{caption}
\RequirePackage{needspace}

%%======== Can use any of these fonts ========
%\RequirePackage{charter}
%\RequirePackage[scaled]{helvet}
%\RequirePackage{bookman}
%\RequirePackage{times}
%\RequirePackage[default]{opensans} %fosfamily
%\usepackage{antpolt}
% Math fonts
%\RequirePackage{mathpazo} % Palatino
%\usepackage{euler} % for math fints

% Use Linux Libertine as the main font. Does not include a typewriter font.
\RequirePackage[tt=false]{libertine}
\RequirePackage[libertine,bigdelims,vvarbb]{newtxmath}

% Use the typewriter font from lmodern, scaled up to match Charter's xheight.
% You may wish to add the "p" option to use the proportional font instead of
% the monospaced one, which might look nicer in cases where you do not need
% aligned columns
\RequirePackage[scaled=1.1]{zlmtt}

%%======== Margins and column spacing ========
\RequirePackage[letterpaper,left=.75in,right=.75in,top=.88in,bottom=.85in,
  headheight=14pt,headsep=15pt,footskip=25pt]{geometry}
\setlength{\columnsep}{20pt}
\setlength{\parindent}{1em}
\setlength{\parskip}{0pt}
\pagestyle{fancy}
\fancyhf{}
\fancyhead[L]{\footnotesize FortisWire\quad\textit{Preprint}}
\fancyhead[R]{\footnotesize FortisNet.io}
\fancyfoot[C]{\footnotesize\thepage}
\renewcommand{\headrulewidth}{0pt}
\fancypagestyle{firststyle}{\fancyhf{}\fancyfoot[C]{\footnotesize\thepage}}
\makeatletter
\renewcommand{\maketitle}{%
\twocolumn[{\centering
  {\sffamily\fontsize{17}{20}\selectfont\bfseries\@title\par}
  \vspace{6pt}{\large\@author\par}
  \vspace{3pt}{\footnotesize\@date\par}
  \vspace{6pt}\href{https://fortisnet.io}{\includegraphics[height=11pt]{fortisnet.pdf}}\par
  \vspace{11pt}}]\thispagestyle{firststyle}}
\makeatother
\renewenvironment{abstract}{\section*{Abstract}}{\par}
\titleformat{\section}{\sffamily\bfseries\large}{\thesection}{.7em}{#1}
\titleformat{\subsection}{\sffamily\bfseries\normalsize}{\thesubsection}{.6em}{#1}
\titlespacing*{\section}{0pt}{9pt plus 2pt}{3pt}
\titlespacing*{\subsection}{0pt}{6pt plus 1pt}{2pt}
\setlength{\dbltextfloatsep}{11pt plus 2pt}
\setlength{\dblfloatsep}{10pt plus 2pt}
\setcounter{dbltopnumber}{3}
\renewcommand{\dbltopfraction}{.78}
\renewcommand{\dblfloatpagefraction}{.58}
\renewcommand{\textfraction}{.12}
