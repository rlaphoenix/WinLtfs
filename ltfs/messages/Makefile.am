##
##  %Z% %I% %W% %G% %U%
##
##  ZZ_Copyright_BEGIN
##
##
##  Licensed Materials - Property of IBM
##
##  IBM Linear Tape File System Single Drive Edition Version 2.2.0.2 for Linux and Mac OS X
##
##  Copyright IBM Corp. 2010, 2014
##
##  This file is part of the IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X
##  (formally known as IBM Linear Tape File System)
##
##  The IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X is free software;
##  you can redistribute it and/or modify it under the terms of the GNU Lesser
##  General Public License as published by the Free Software Foundation,
##  version 2.1 of the License.
##
##  The IBM Linear Tape File System Single Drive Edition for Linux and Mac OS X is distributed in the
##  hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
##  implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
##  See the GNU Lesser General Public License for more details.
##
##  You should have received a copy of the GNU Lesser General Public
##  License along with this library; if not, write to the Free Software
##  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
##  or download the license from <http://www.gnu.org/licenses/>.
##
##
##  ZZ_Copyright_END
##
######################################################################################
##
## COMPONENT NAME:  IBM Linear Tape File System
##
## FILE NAME:       Makefile.am
##
## DESCRIPTION:     Automake template for LTFS message libraries.
##
## AUTHOR:          Brian Biskeborn
##                  IBM Almaden Research Center
##                  bbiskebo@us.ibm.com
##
######################################################################################
##
##  (C) Copyright 2015, 2016 Hewlett Packard Enterprise Development LP
## 
##  10/08/10 Add ltotape to list of RESOURCES
##
######################################################################################

##
## Each program, plugin and libltfs.dll carries its messages as a STRINGTABLE
## resource compiled from <module>.rc here.
##
MESSAGE_OBJECTS = \
	libltfs.lo \
	ltfs.lo \
	mkltfs.lo \
	ltfsck.lo \
	driver_file.lo \
	driver_ltotape.lo \
	iosched_fcfs.lo \
	iosched_unified.lo \
	kmi_flatfile.lo \
	kmi_simple.lo

SUFFIXES = .rc .lo

all-local: $(MESSAGE_OBJECTS)

.rc.lo:
	$(LIBTOOL) --tag=RC --mode=compile $(RC) $< -o $@

clean-local:
	rm -rf $(MESSAGE_OBJECTS) $(MESSAGE_OBJECTS:.lo=.o) .libs
