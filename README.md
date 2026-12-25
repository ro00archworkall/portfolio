# David Roush Portfolio

This repository contains my (David Roush's) personal portfolio site and connected projects.

https://davidrsite.vercel.app

![The homepage of the site](docs/homepage.jpg)

## The work

**Detroit permit tracker.**
[Page][1], [code][8]

This project performs an hourly scrape of the Detroit Open Data Portal to filter building permit data to unique new housing units, which the page shows for a given range of dates. This is performed by a SQL query assisted by python, before it is passed to a C++ visualization suite that represents all permits as isometric drawings through a consistent set of rules depending on the amount of data available for a given permit.

**Commuter rail model.**
[Page][2], [code][9]

This project contains an interactive visualization of the impact on commuting from a theoretical commuter (or inter-city) rail alignment through Metro Detroit broken down by mode of travel. It is produced from Census LODES commuting data.

**Homicide tracker.**
[Page][7]

This project provides a year-to-date count of homicides for as many cities over 200,000 residents as have a semi-consistent method of live tracking. Counts are collected through various methods depending on the type of source available.

**Clothes scanning.**
[Page][3]

This page details the concept and provides an interactive simulation for a software to allow a user to produce a set of images cropped to a garment with the remainder of the image transparent from a single video of the user holding up many garments. It is designed to produce the images in approximately the time it takes to record the video.

**Room radio indexing.**
[Page][4]

This page details the concept and current state of research and development for a system of locating RFID tags in an approximately bedroom-sized space. It includes an interactive visualization and paperlet of progress so far.

**Maps.**
[Page][5]

This is a page of maps.

**Architecture.**
[Page][6]

This is my latest architecture portfolio.

<!-- The link addresses for the entries above. Nothing in this block shows on the page. -->

[1]: https://davidrsite.vercel.app/permits
[2]: https://davidrsite.vercel.app/transit
[3]: https://davidrsite.vercel.app/projects/clothes_scanning/
[4]: https://davidrsite.vercel.app/projects/room_radio_indexing/
[5]: https://davidrsite.vercel.app/maps
[6]: https://davidrsite.vercel.app/architecture
[7]: https://homicide-tracker.vercel.app
[8]: data_processing/permits
[9]: data_processing/transit

## Structure

![Diagram of the folders and files in this repository](docs/structure.svg)

## How this was built

The content on this site is an amalgamation and synthesis of content of varied types over a few years, although the vast majority of which was produced in the third and fourth quarters of 2026.

AI was used in the production of much of the site, specifically most commonly Anthropic Claude models Opus 5.5 and Fable 5.2. AI was used most extensively to produce code instantiating visual and UI decisions, most typically from a series of 20-30 instructions per page, and/or hand produced digital or physical mockups provided. AI also assisted in data processing code, with most common frameworks including a conceptual flow of data transformation provided to the AI, with a series of repeated tests and alterations until the desired outcome was achieved. Some data processing code was written by hand, and much of the code was produced in a process somewhere between the two aforementioned methods.

| Medium of work                                                                                   | AI generated content |
|--------------------------------------------------------------------------------------------------|----------------------|
| Photographs                                                                                      | None                 |
| Hand sketches and hand drawings                                                                  | None                 |
| Physical models                                                                                  | None                 |
| Any content displayed within the architecture portfolio                                          | None                 |
| The handwriting on the projects page                                                             | None                 |
| The resume                                                                                       | None                 |
| The written text on the site's pages                                                             | Under 5%             |
| Maps                                                                                             | Under 5%             |
| The website's code: pages, page pieces, styles and the interactive visualizations                | Over 5%              |
| The data processing code: Python, SQL and C++                                                    | Over 5%              |
| The drawings that code generates: the permit drawings, the city map and the homepage cutting mat | Over 5%              |
| The structure diagram in this document                                                           | Over 5%              |
| The LICENSE file and the README files, including this one                                        | Over 5%              |

The README files and the license are in the last group mainly for reasons of accuracy. AI was used to recall the steps of each workflow correctly and to draft proper credits and license terms.

Statement of Accuracy of Data Processing:

I cannot guarantee the accuracy of the figures on this site. They depend on public sources that are themselves sometimes wrong, late or revised. What I can say is that no headline number here was accepted at face value. Each one was checked before it was published, by methods such as confirming that the parts add up to the total, reading individual records against their own descriptions, and comparing results with independent counts where one exists. Where a source record was found to be wrong, the correction and its reason are written down in that project's own README.

Statement of Accuracy of Statement in this Section:

This section is a courtesy, not a formal statement. Unlike the license below, it is written in plain language and carries no legal weight. I have tried to describe how the work was made fairly and accurately, but it summarizes a long process from memory and records, and I do not claim it is complete or exact in every detail. It should be read as a good-faith account and not as a sworn or binding one.

## Credits and license

Data

- City of Detroit open data portal: building permits, parcels, buildings, streets and neighborhood outlines
- U.S. Census Bureau, LODES8: commuting tables
- U.S. Department of Transportation, North American Rail Network: rail lines
- OpenStreetMap contributors: the rail corridor and water outlines

Libraries

- [Clipper2](https://github.com/AngusJohnson/Clipper2) by Angus Johnson, under the Boost Software License
- [JSON for Modern C++](https://github.com/nlohmann/json) by Niels Lohmann, under the MIT License
- [Astro](https://astro.build), [sharp](https://sharp.pixelplumbing.com) and [D3](https://d3js.org)

The data processing code is released under the MIT License. The website and all content are all rights reserved. The full terms are in [LICENSE](LICENSE).
