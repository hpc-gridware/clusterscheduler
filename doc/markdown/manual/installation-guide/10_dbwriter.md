# Installing DBWriter

DBWriter is a xxQS_NAMExx component that is responsible for writing reporting data to a relational database.

It is available for Gridware Cluster Scheduler only.

It was part of Sun Grid Engine (SGE) under the name ARCo (Accounting and Reporting Console).

Two installation modes are supported: an *interactive* installation that walks you through every parameter, and an *automatic* installation driven by a configuration template - useful for unattended deployments and for automation.

## Prerequisites

Before installing DBWriter make sure to have the following requirements met:

* A database server is installed (supported are PostgreSQL, MySQL, Oracle).
* The database is accessible from the DBWriter host.
* On the DBWriter host, Java 11 or higher must be installed. The DBWriter host can be any host that can access the database server and the xxQS_NAMExx installation directory.
* DBWriter uses JDBC to connect to the database. Get the JDBC driver for your database server.
  * It is a jar file, e.g., for PostgreSQL: `postgresql-42.7.7.jar`
  * You usually get it from the database vendor's website.
  * Copy it into the `$SGE_ROOT/dbwriter/lib` directory.

### Database

DBWriter requires a database server to be installed.
Supported database servers are PostgreSQL, MySQL, and Oracle.

For the following examples, we assume that the database is called `arco` and the user `arco_write` has write access to the database.
The user `arco_read` has read access to the database.

#### PostgreSQL

Install PostgreSQL. Follow the instructions on the PostgreSQL website for your operating system.
Configure PostgreSQL to allow remote connections and access to the database server from the DBWriter host.

As an administrative user, usually `postgres` on the database server:

```bash
$ createuser -P arco_write
$ createuser -P arco_read
$ createdb -O arco_write arco
```

#### MySQL

As an administrative user, usually `root` on the database server:

```bash
mysql
mysql> CREATE USER 'arco_write'@'%' IDENTIFIED BY 'secret';
mysql> CREATE USER 'arco_read'@'%' IDENTIFIED BY 'secret';
mysql> CREATE DATABASE arco;
mysql> GRANT ALL PRIVILEGES ON arco.* TO 'arco_write'@'%';
mysql> GRANT SELECT ON arco.* TO 'arco_read'@'%';
```

#### Oracle

TBD

### Java

DBWriter requires Java 11 or higher to be installed on the system.

Best install from OS packages, e.g.,

* `openjdk-17-jre` on Debian/Ubuntu
* `java-17-openjdk` on Rocky Linux/RHEL

## Interactive Installation

Source the xxQS_NAMExx environment script from the Gridware Cluster Scheduler installation directory.

As root in the `$SGE_ROOT` directory:

```bash
tar xzf <path to gcs-<version>-arco.tar.gz>
cd dbwriter
./inst_dbwriter
```

### Accept the license agreement
```text

                      End User License Agreement (EULA)
                      =================================
                                (as of 09/2024)

1. General information, scope of application

1.1 The General Terms and Conditions (hereinafter referred to as “GTC”) of
the company

    HPC-Gridware GmbH,
    Johanna-Kinkel-Str. 1,
    93049 Regensburg

(hereinafter referred to  as “HPC-Gridware”)  consist of the General Terms
and Conditions

    https://www.hpc-gridware.com/terms-conditions/

and the supplementary  special contractual  terms and conditions  (hereinafter
referred to as “STC”) of the various  business areas (in particular “STC
Software”

    https://www.hpc-gridware.com/terms-and-conditions-software/

and "STC SLA"

    https://www.hpc-gridware.com/terms-and-conditions-SLA/

). In the following, the abbreviation  “GTC” is used for the framework GTC
and the STCs in their entirety.

[...]

6.3 If the parties are  merchants within the meaning  of the German Commercial
Code, special funds under  public law or legal entities  under public law, the
registered office of HPC-Gridware shall be the exclusive place of jurisdiction
for all claims  arising from the  legal relationship  with the  customer. This
also applies to customers  who do not have a general  place of jurisdiction in
the European  Union and to  customers who have  moved their domicile  or usual
place of residence to a country outside  the European Union after concluding a
contract. Irrespective of this, however,  HPC-Gridware is also entitled to sue
the customer at his general place of jurisdiction.
Do you agree with that license? (y/n) [n] >> y
```

### Start the installation
```text

Welcome to the Gridware Cluster Scheduler dbwriter module installation
----------------------------------------------------------------------
The installation will take approximately 5 minutes

Hit <RETURN> to continue >> 
```

Press `RETURN`.


### Specify / confirm the SGE_ROOT directory
```text
Checking $SGE_ROOT directory
----------------------------

The Cluster Scheduler root directory is:

   $SGE_ROOT = /opt/gcs

If this directory is not correct (e.g. it may contain an automounter
prefix) enter the correct path to this directory or hit <RETURN>
to use default [/opt/gcs] >>
```
Press `RETURN`.
```text

Your $SGE_ROOT directory: /opt/gcs

Hit <RETURN> to continue >> 
```
Press `RETURN`.

### Specify / confirm the SGE_CELL setting
```text
Cluster Scheduler cells
-----------------------

Cluster Scheduler supports multiple cells.

If you are not planning to run multiple Cluster Scheduler clusters or if you don't
know yet what is a Cluster Scheduler cell it is safe to keep the default cell name

   default

If you want to install multiple cells you can enter a cell name now.

The environment variable

   $SGE_CELL=<your_cell_name>

will be set for all further Cluster Scheduler commands.

Enter cell name [default] >> 
```
Press `RETURN`.
```text
Using cell >default<. 
Hit <RETURN> to continue >> 
```
Press `RETURN`.

### Specify the JAVA installation to use
```text
Java setup
----------

ARCo needs at least java 11

Enter the path to your java installation [] >> 
```
Enter the path to the Java installation.

If the environment variable `JAVA_HOME` is set, this java installation will be preselected and you just have to press `RETURN`.
Otherwise enter the path to the Java installation, e.g. `/usr/lib/jvm/java-17-openjdk-amd64`
and press `RETURN`.

### Use the existing dbwriter configuration file
If `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf` exists, e.g. when DBWriter is installed again, the
installer offers to use it:
```text
Dbwriter configuration file
---------------------------

/opt/gcs/default/common/dbwriter.conf found.

Do you want to use the existing dbwriter configuration file? (y/n) [y] >>
```
Press `RETURN` to use it. The installer then asks all of the following questions with the settings
of `dbwriter.conf` as defaults, including the database type and the additional JDBC URL parameters.
Press `RETURN` to keep a setting, or enter a new value. At the password questions, `RETURN` keeps
the current password; the installer does not show it. If you select a different database type, the
installer offers the defaults of that type for the port, the schema and the tablespaces.

The settings of `dbwriter.conf` that the installer does not ask for, `DBWRITER_CONTINOUS`,
`DBWRITER_SQL_THRESHOLD` and `DBWRITER_PROCESSING_DELAY`, keep their values.

Enter `n` to set up DBWriter like a new installation, without defaults from `dbwriter.conf`.

### Select the database type
```text
Setup your database connection parameters
-----------------------------------------

Enter your database type ( o = Oracle, p = PostgreSQL, m = MySQL ) [] >> 
```
Select the database type, in this example we'll use `p` for PostgreSQL and press `RETURN`.

For Oracle, the installer then asks for the protocol of the connection:
```text
Enter the protocol of the Oracle connection, tcp or tcps (TLS) [tcp] >>
```
Press `RETURN` for an unencrypted connection, or enter `tcps` for a connection encrypted with TLS.
With `tcps`, the pre-selected port is 2484 instead of 1521.

### Specify the database host
```text
Enter the name of your postgresql database host [] >>
```
Enter the name of the database host and press `RETURN`.

### Enter the port of the database service
```text
Enter the port of your postgresql database [5432] >>
```
Usually the pre-selected port is fine, press `RETURN`.

If you have changed the port for your specific database installation to a port number different to the default port, then specify the port number here and press `RETURN`.

### Specify the name of the database
```text
Enter the name of your postgresql database [arco] >> 
```
Enter the name of the database and press `RETURN`, or just press `RETURN` if you use the default database name.

### Specify additional JDBC URL parameters
```text
Additional JDBC URL parameters are passed to the JDBC driver, e.g. for an
encrypted connection. Enter them as name=value pairs separated by '&',
e.g. sslmode=verify-full&sslrootcert=/path/to/root.crt, or none.
Enter the additional JDBC URL parameters [none] >>
```
Press `RETURN` if the connection needs no additional parameters.

Otherwise enter the parameters as `name=value` pairs separated by an ampersand, and press
`RETURN`. The installer appends them to the JDBC URL
(`jdbc:postgresql://<host>:<port>/<database>?<parameters>`) and passes them to the JDBC driver as
they are. Which parameters are available depends on the JDBC driver, e.g. settings for an encrypted
connection or for TCP keepalive. The installer does not check the parameters; a wrong parameter
makes the database connection test fail with the message of the JDBC driver.

The parameters are stored as part of `DBWRITER_URL` in `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf`. A
reinstallation that uses the existing dbwriter configuration file offers them as the default.

For the parameters of an encrypted connection, see the section **Encrypt the Database Connection**.

### Specify the name of the database user doing write operations
```text
Enter the name of the database user [arco_write] >> 
```
Enter the name of the database user to use for write operations and press `RETURN`,
or just press `RETURN` if you use the default database user name.

### Enter the password of the database write user
```text
Enter the password of the database user >> 
```
Enter the password of the database user and press `RETURN`.

If the installer uses the existing dbwriter configuration file, or repeats the questions, press
`RETURN` to keep the current password.

### Enter the table space to use for the arco database
```text
Enter the name of TABLESPACE for tables [pg_default] >> 
```
Press `RETURN` to use the default table space, 
unless you have a specific table space for the arco database. In this case enter the table space name here and press `RETURN`.

### Enter the name of the table space to use for indexes
```text
Enter the name of TABLESPACE for indexes [pg_default] >> 
```
Press `RETURN` to use the default table space,
unless you have a specific table space for indexes. In this case enter the table space name here and press `RETURN`.

### Specify the database schema
```text
Enter the name of the database schema [public] >>
```
Enter the name of the database schema and press `RETURN`, or just press `RETURN` if you use the default database schema.

### Specify the name of a user having the right to read from the database
```text
Applications should connect to the database as a user which has restricted
access. The name of this database user is needed to grant him access to the sge tables
and must be different from arco_write.

Enter the name of this database user [arco_read] >> 
```
Press `RETURN` to use the default database user name,
unless you have a specific database user name for read access.


### Test the database connection
```text
Database connection test
------------------------

Searching for the jdbc driver org.postgresql.Driver 
in directory /opt/gcs/dbwriter/lib

OK, jdbc driver found

Should the connection to the database be tested? (y/n) [y] >> 
```
Press `RETURN` to test the database connection.

In case of connection issues, the error message from the JDBC library will be printed, e.g.,
```text
Test database connection to 'jdbc:postgresql://pgdb.example.com:5432/arco' ...
SEVERE: Can not get a connection to jdbc:postgresql://pgdb.example.com:5432/arco
SEVERE: FATAL: password authentication failed for user "arco_write"
Failed (3)
Do you want to repeat database connection setup? (y/n) [y] >> 
```
Fix the issue and press `RETURN` to try again.

### Specify the DBWriter interval
In this interval will DBWriter process the `reporting` file written by `sge_qmaster`.
```text
Generic parameters
------------------

Enter the interval between two dbwriter runs in seconds [60] >> 
```
Accept the default value by pressing `RETURN`, or enter a different value and press `RETURN`.

### Specify the DBWriter spool directory
```text
Enter the path of the dbwriter spool directory [/opt/gcs/default/spool/dbwriter]>>
```
Accept the default value by pressing `RETURN`.

### Specify the path to a file defining rules

DBWriter has a rule engine which allows generating derived values from values in the database,
as well as rules for the deletion of outdated data.
DBWriter comes with a default rule file, but you can also specify a file with your own rules.
```text
Enter the file with the derived value rules [/opt/gcs/dbwriter/database/postgres/dbwriter.xml] >>
```
Press `RETURN` to use the default rule file.

### Specify the log level DBWriter will use for writing its log file
```text
The dbwriter can run with different debug levels
Possible values: WARNING INFO CONFIG FINE FINER FINEST
Enter the debug level of the dbwriter [INFO] >> 
```
Press `RETURN` to use the default log level.

### Review and confirm the settings
```text
All parameters are now collected
--------------------------------

        SGE_ROOT=/opt/gcs
        SGE_CELL=default
       JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64/ (17.0.17)
          DB_URL=jdbc:postgresql://pgdb.example.com:5432/arco
         DB_USER=arco
       READ_USER=arco_read
      TABLESPACE=pg_default
TABLESPACE_INDEX=pg_default
       DB_SCHEMA=public
        INTERVAL=60
       SPOOL_DIR=/opt/gcs/default/spool/dbwriter
    DERIVED_FILE=/opt/gcs/dbwriter/database/postgres/dbwriter.xml
     DEBUG_LEVEL=INFO

Are these settings correct? (y/n) [y] >> 
```
If all values are OK, press `RETURN` to start the actual installation.

Otherwise enter `n`. The installer repeats the questions with the values just entered as defaults.

### Confirm creation / upgrade of the database schema
```text
Database model installation/upgrade
-----------------------------------
Query database version ... no sge tables found
New version of the database model is needed

Should the database model be upgraded to version 10 6.2u1? (y/n) [y] >> 
```
Press `RETURN` to upgrade the database schema.
```text
Upgrade to database model version 10 6.2u1... 

Install version 6.0 (id=0) -------
Create table public.sge_job
Create index sge_job_idx0
Create index sge_job_idx1
create table sge_job_usage
Create table sge_job_log
Create table sge_job_request
Create table sge_queue
Create index sge_queue_idx0
Create table sge_queue_values
Create index sge_queue_values_idx0
Create table sge_host
[...]
Recreate view view_jobs_completed
grant privileges on view_jobs_completed to arco_read
Drop primary key constraint on sge_version table
Create compound primary key for sge_version
Update version table
committing changes
Version 6.2u1 (id=10) successfully installed
OK

Create start script sgedbwriter in /opt/gcs/default/common

Create configuration file for dbwriter in /opt/gcs/default/common

Hit <RETURN> to continue >> 
```
You should see output as above.
Press `RETURN` to continue.

### Install the startup script
```text
dbwriter startup script
-----------------------

We can install the startup script that will
start dbwriter at machine boot (y/n) [y] >> 
```
If you want DBWriter to start automatically at machine boot, press `RETURN` to continue.
Depending on your operating system, this will add DBWriter to the OSes init system (e.g., sysv init, systemd, Solaris SMF).

On Linux you will see output similar to the following:
```text
Using slice name from /opt/gcs/default/common/slice_name: ocs6444
Installed dbwriter systemd unit file to /etc/systemd/system/ocs6444-dbwriter.service
```

If you do not want DBWriter to start automatically at boot time, then enter `n` and press `RETURN`.

### Congratulations! Your DBWriter installation is now complete.
```text
Installation of dbwriter completed
```

### Check if DBWriter is running:

The DBWriter init script can be used to check if DBWriter is running:
```bash
$SGE_ROOT/$SGE_CELL/common/sgedbwriter status
dbwriter is running (pid 4131759)
```

On a host running systemd, you can check the status of the service, e.g.,:
```bash
systemctl status ocs6444-dbwriter
● ocs6444-dbwriter.service - Cluster Scheduler dbwriter service
     Loaded: loaded (/etc/systemd/system/ocs6444-dbwriter.service; enabled; preset: enabled)
     Active: active (running) since Wed 2026-04-22 13:13:43 CEST; 12min ago
    Process: 4131697 ExecStart=/opt/gcs/default/common/sgedbwriter start (code=exited, status=0/SUCCESS)
   Main PID: 4131759 (java)
      Tasks: 52 (limit: 75992)
     Memory: 110.1M (peak: 121.8M)
        CPU: 1.975s
     CGroup: /ocs6444.slice/ocs6444-dbwriter.service
             ├─4131757 /bin/sh /opt/gcs/default/common/sgedbwriter start
             └─4131759 /usr/lib/jvm/java-17-openjdk-amd64//bin/java -server -classpath /opt/gcs/dbwriter/lib/angus-activation-2.0.3.jar:/opt/gcs/dbwriter/lib/>

Apr 22 13:13:42 host1 systemd[1]: Starting ocs6444-dbwriter.service - Cluster Scheduler dbwriter service...
Apr 22 13:13:42 host1 sgedbwriter[4131697]: Creating dbwriter spool directory /opt/gcs/default/spool/dbwriter
Apr 22 13:13:42 host1 sgedbwriter[4131697]: starting dbwriter
Apr 22 13:13:43 host1 sgedbwriter[4131697]: dbwriter started (pid=4131759)
Apr 22 13:13:43 host1 systemd[1]: Started ocs6444-dbwriter.service - Cluster Scheduler dbwriter service.
```

### Check the DBWriter log file

DBWriter by default writes its log file to `$SGE_ROOT/$SGE_CELL/spool/dbwriter/dbwriter.log`.
It is a text file you can view with `cat` or `tail` or in a text editor.

You should see output like the following from the DBWriter startup:
```text
22/04/2026 13:13:42|host1|.ReportingDBWriter.initLogging|I|Starting up Gridware Cluster Scheduler dbwriter (Version 9.1.1prealpha) ---------------------------
22/04/2026 13:13:42|host1|r.ReportingDBWriter.initialize|I|Connection to db jdbc:postgresql://pgdb.example.com:5432/arco
22/04/2026 13:13:43|host1|r.ReportingDBWriter.initialize|I|Found database model version 10
22/04/2026 13:13:43|host1|tingDBWriter.getDbWriterConfig|I|calculation file /opt/gcs/dbwriter/database/postgres/dbwriter.xml has changed, reread it
22/04/2026 13:13:43|host1|Writer$VacuumAnalyzeThread.run|I|Next vacuum analyze will be executed at 23.04.26 12:11
22/04/2026 13:13:43|host1|ngDBWriter$StatisticThread.run|I|Next statistic calculation will be done at 22.04.26 14:13
```

Once reporting is enabled and data is processed, you should see output like the following:
```text
22/04/2026 13:25:43|host1|er.file.FileParser.processFile|I|Renaming reporting  to reporting.processing
22/04/2026 13:25:43|host1|iter.file.FileParser.parseFile|I|Deleting file reporting.processing
22/04/2026 13:25:43|host1|le.FileParser.createStatistics|I|Processed 16 lines in 0,02s (1000 lines/s)
22/04/2026 13:25:43|host1|rtingDBWriter.logEventDuration|I|calculating derived values took 0 hours 0 minutes
22/04/2026 13:25:43|host1|rtingDBWriter.logEventDuration|I|deleting outdated values took 0 hours 0 minutes
22/04/2026 13:25:43|host1|BWriter$DerivedValueThread.run|I|Next regular task (derived values and delete) will be done at 22.04.26 14:11
22/04/2026 13:26:43|host1|er.file.FileParser.processFile|I|Renaming reporting  to reporting.processing
22/04/2026 13:26:43|host1|iter.file.FileParser.parseFile|I|Deleting file reporting.processing
22/04/2026 13:26:43|host1|le.FileParser.createStatistics|I|Processed 12 lines in 0,01s (923,08 lines/s)
22/04/2026 13:27:43|host1|er.file.FileParser.processFile|I|Renaming reporting  to reporting.processing
22/04/2026 13:27:43|host1|iter.file.FileParser.parseFile|I|Deleting file reporting.processing
...
```

## Automatic Installation

The automatic installation reads all configuration values from a template file and runs through the same installation steps as the interactive mode without prompting.

It is useful for unattended deployments, for example as part of configuration management or in test pipelines.

### Prerequisites

The same prerequisites apply as for the interactive installation:

* A reachable database server (PostgreSQL, MySQL, or Oracle).
* Java 11 or higher on the DBWriter host.
* The JDBC driver jar copied into `$SGE_ROOT/dbwriter/lib`.
* A working qmaster installation - DBWriter shares its `$SGE_ROOT/$SGE_CELL/common/cluster_name` and `bootstrap` files.

### Pick the matching template

Three database-specific templates are shipped in `$SGE_ROOT/dbwriter/util/`:

* `inst_dbwriter_template_postgres.conf`
* `inst_dbwriter_template_oracle.conf`
* `inst_dbwriter_template_mysql.conf`

Each one carries database-specific defaults (port, schema, tablespace names, path to the dbwriter rules file). Copy the one that matches your database to a writable location and edit it.

```bash
cp $SGE_ROOT/dbwriter/util/inst_dbwriter_template_postgres.conf /tmp/dbwriter_auto.conf
chmod 600 /tmp/dbwriter_auto.conf
$EDITOR /tmp/dbwriter_auto.conf
```

### Configure the template

Set every variable to a value that matches your environment. The installer aborts if a required value is missing or invalid, listing exactly which entry is wrong.

| Variable | Description |
| --- | --- |
| `SGE_ROOT` | Absolute path to the Cluster Scheduler installation. |
| `CELL_NAME` | Cell name below `SGE_ROOT` (typically `default`). |
| `JAVA_HOME` | Path to a Java 11 (or newer) installation. |
| `DB_TYPE` | `postgresql`, `oracle`, or `mysql`. The installer derives the JDBC driver from this value. |
| `DB_HOST` / `DB_PORT` / `DB_NAME` | Database server location and database name. The JDBC URL is built from these three values. |
| `DB_PROTOCOL` | Oracle only: `tcp`, or `tcps` for a connection encrypted with TLS. |
| `DB_URL_PARAMS` | Optional additional JDBC URL parameters, `name=value` pairs separated by an ampersand, appended to the JDBC URL. Empty for none. |
| `DB_USER` / `DB_PW` | Database user that owns the dbwriter tables and its password. |
| `READ_USER` | Read-only database user used by reporting applications. Must differ from `DB_USER`. |
| `READ_USER_PW` | Password for `READ_USER`. Required for Oracle (used to create synonyms), may be empty for PostgreSQL and MySQL. |
| `DB_SCHEMA` | Database schema. `public` for PostgreSQL, the write user for Oracle, `n/a` for MySQL. |
| `TABLESPACE` / `TABLESPACE_INDEX` | Tablespaces for tables and indexes. `n/a` for MySQL. |
| `DBWRITER_INTERVAL` | Polling interval in seconds (default `60`). |
| `SPOOL_DIR` | DBWriter spool directory (log files, pid file). |
| `DBWRITER_CALCULATION_FILE` | Path to the derived-value rules file shipped with DBWriter for your database type. |
| `DBWRITER_REPORTING_FILE` | JSONL reporting file produced by `sge_qmaster`. |
| `DBWRITER_DEBUG` | One of `WARNING`, `INFO`, `CONFIG`, `FINE`, `FINER`, `FINEST`. |
| `ADD_TO_RC` | `true` to register DBWriter as a system service (SMF on Solaris, systemd on Linux when available) so it starts at boot, `false` otherwise. |

Since the file contains the database password, restrict its permissions (`chmod 600`) and delete it after the installation.

### Run the installer

As root in the `$SGE_ROOT/dbwriter` directory, pass the absolute path of your template to `-auto`:

```bash
cd $SGE_ROOT/dbwriter
./inst_dbwriter -auto /tmp/dbwriter_auto.conf
```

The installer prints what it is doing - reading the template, validating it, setting up the database connection, installing or upgrading the database model, creating the startup script and the dbwriter configuration file, and (if `ADD_TO_RC="true"`) registering and starting the service. No prompts are issued and no screens are cleared.

On success the last line of output is:

```text
Installation of dbwriter completed
```

On failure the installer exits with a non-zero exit code and prints a message describing the problem (missing or invalid template values, database connection failure, missing JDBC driver, etc.).

Once the installation has succeeded, remove the template file - it still contains the cleartext database password:

```bash
rm /tmp/dbwriter_auto.conf
```

## Encrypt the Database Connection

Without additional settings, the JDBC drivers do not protect the connection between DBWriter and the
database server against an attacker in the network:

* The PostgreSQL driver (`sslmode=prefer`) and the MySQL driver (`sslMode=PREFERRED`) use TLS
  only if the server offers it, and they do not verify the server certificate.
* The Oracle driver uses an unencrypted connection unless the protocol is `tcps`.

If the database server is not in a trusted network, e.g. a database service of a cloud provider,
configure the driver to require TLS and to verify the server certificate. The settings are JDBC URL
parameters; the following sections list them for each database type.

The settings refer to files on the DBWriter host, e.g. the certificate of the certificate authority
(CA) that issued the server certificate. Note the following:

* Specify the files with absolute paths.
* The files must be readable by `root`, who runs the installer and its database connection test,
  and by the admin user of the xxQS_NAMExx installation, who runs DBWriter.
* Only `root` may be allowed to modify the files. Whoever can replace the CA certificate can
  redirect DBWriter to a different database server.
* The host name in the JDBC URL must be a name that is contained in the server certificate. A
  connection to an IP address or to an alias of the host fails if the certificate does not
  contain it.

### PostgreSQL

```text
sslmode=verify-full&sslrootcert=/etc/ocs/dbwriter/db-ca.crt
```

* `sslmode=verify-full` requires TLS and verifies that the server certificate is issued by the CA in
  `sslrootcert` and contains the host name of the JDBC URL.
* `sslrootcert` is a PEM file with the CA certificate. Cloud providers publish the CA certificates
  of their database services for download. If the parameter is missing, the driver reads
  `.postgresql/root.crt` in the home directory of the user running the driver, which differs between
  the installer and DBWriter.

### MySQL

```text
sslMode=VERIFY_IDENTITY&trustCertificateKeyStoreUrl=file:/etc/ocs/dbwriter/db-truststore.p12&trustCertificateKeyStorePassword=<password>
```

* `sslMode=VERIFY_IDENTITY` requires TLS and verifies that the server certificate is issued by a CA
  in the trust store and contains the host name of the JDBC URL.
* `trustCertificateKeyStoreUrl` is a Java trust store (PKCS12 or JKS) with the CA certificate.
  Create it with the `keytool` command of the Java installation:

  ```bash
  keytool -importcert -noprompt -alias db-ca -file db-ca.pem \
          -keystore /etc/ocs/dbwriter/db-truststore.p12 -storepass <password>
  ```

* `trustCertificateKeyStorePassword` is the password of the trust store. The trust store contains
  public certificates only; the password protects its integrity, not a secret. Some versions of
  the MySQL driver cannot open a trust store without the password.

The certificates that a MySQL server generates on its first start do not contain the host name,
and `VERIFY_IDENTITY` fails with them. Configure the MySQL server with a certificate that contains
the host name (server parameters `ssl_ca`, `ssl_cert` and `ssl_key`). `sslMode=VERIFY_CA` verifies
the CA only, but not the host name, and is the weaker alternative.

### Oracle

Use the protocol `tcps` (installer question for the protocol, or `DB_PROTOCOL="tcps"` in the
template) and the following parameters:

```text
wallet_location=/etc/ocs/dbwriter/wallet&ssl_server_dn_match=true
```

* `wallet_location` is a directory with an auto-login Oracle wallet (`cwallet.sso`) that contains
  the CA certificate. An auto-login wallet needs no password. Create it with the `orapki` command
  of an Oracle client installation:

  ```bash
  orapki wallet create -wallet /etc/ocs/dbwriter/wallet -auto_login_only
  orapki wallet add -wallet /etc/ocs/dbwriter/wallet -trusted_cert -cert db-ca.pem -auto_login_only
  ```

* `ssl_server_dn_match=true` verifies that the server certificate contains the host name of the
  JDBC URL.
* Reading an Oracle wallet requires the Oracle PKI library. Copy `oraclepki.jar` into
  `$SGE_ROOT/dbwriter/lib`, next to the JDBC driver. JDBC drivers older than version 23 also need
  `osdt_core.jar` and `osdt_cert.jar`. The files are part of the Oracle JDBC driver package and
  of an Oracle installation (directory `$ORACLE_HOME/jlib`); use the files of the same version as
  the JDBC driver.
* Parameters in the JDBC URL require version 19 or newer of the Oracle JDBC driver.

### Apply the Settings

For a new installation, enter the parameters at the installer question for additional JDBC URL
parameters, or set `DB_URL_PARAMS` in the template of the automatic installation. The database
connection test of the installer fails if the server certificate cannot be verified.

For an existing installation:

1. Append the parameters to `DBWRITER_URL` in `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf`, separated
   from the URL by `?`, or by an ampersand if the URL already contains parameters. For Oracle, also
   change the URL to the form `jdbc:oracle:thin:@tcps://<host>:<port>/<service>`.
2. Restart DBWriter, e.g. with `systemctl restart ocs<port>-dbwriter.service`, or with
   `$SGE_ROOT/$SGE_CELL/common/sgedbwriter stop` and `start`.
3. Check the DBWriter log file `$SGE_ROOT/$SGE_CELL/spool/dbwriter/dbwriter.log`. If the
   connection fails, it contains the message of the JDBC driver.

Alternatively, run `inst_dbwriter` again and use the existing dbwriter configuration file. Enter the
parameters at the question for additional JDBC URL parameters, and for Oracle `tcps` at the
question for the protocol; press `RETURN` at the other questions to keep the current settings. The
installer tests the connection before it writes `dbwriter.conf`, and starts DBWriter again.

`dbwriter.conf` contains the database password and, for MySQL, the trust store password. The
installer creates it readable by the admin user only; keep these permissions. When the installer
and DBWriter show the JDBC URL, in their output and in the log file, they replace the values of
the parameters whose name contains `password` with `*****`.

To check on the database server that the DBWriter connection is encrypted, list the TLS version of
the sessions as an administrative user.

PostgreSQL:

```sql
SELECT a.usename, s.ssl, s.version
  FROM pg_stat_ssl s JOIN pg_stat_activity a USING (pid);
```

MySQL:

```sql
SELECT t.processlist_user, s.variable_value AS ssl_version
  FROM performance_schema.threads t
  JOIN performance_schema.status_by_thread s USING (thread_id)
 WHERE s.variable_name = 'Ssl_version';
```

## Enable reporting in your Cluster Scheduler installation

DBWriter will read the reporting file written by `sge_qmaster` and write the data to the database. The `reporting` file is located in `$SGE_ROOT/$SGE_CELL/common/reporting.jsonl`.

For a list of all configuration options, see the section **DBWriter** in the Admin Guide.

### Enable reporting

Writing of the `reporting` file needs to be enabled in the global configuration.

Edit the global configuration and modify the `reporting_params`:
Set the `reporting=true`, keep the other parameters unchanged:
```bash
qconf -mconf
...
reporting_params             accounting=true reporting=true \
                             flush_time=00:00:05 joblog=true sharelog=00:10:00
...
```

### Add host load values to reporting

The load information of the cluster hosts as well as capacity and availability of consumable resources can be written to the database.

As a first example, we'll make DBWriter write load values `cpu` and `np_load_avg`, as well as the capacity and availability of the `slots` consumable.

Edit the global host and modify the `report_variables` attribute:
```bash
qconf -me global
hostname              global
load_scaling          NONE
complex_values        NONE
user_lists            NONE
xuser_lists           NONE
projects              NONE
xprojects             NONE
usage_scaling         NONE
report_variables      cpu,np_load_avg,slots
```

# Update DBWriter

Updating DBWriter can be done as a binary replacement. In case the update also requires a database schema update,
an upgrade script has to be executed.

The following steps will update DBWriter to the latest version and apply any necessary database schema changes.

## Shutdown DBWriter

You need to be user `root` on the DBWriter host to shut down DBWriter.

If DBWriter has been installed as a Systemd service, shut down DBWriter via Systemd:

```bash
systemctl stop ocs<port>-dbwriter.service
```

otherwise use the `sgedbwriter` script:

```bash
$SGE_ROOT/$SGE_CELL/common/sgedbwriter stop
```

## Backup the DBWriter Directory

You should backup the DBWriter directory before updating.

Make a copy or a `tar` archive of the `$SGE_ROOT/dbwriter` directory.

Back up the database. Follow the instructions of your database management system.

## Prepare the Binary Update

Delete all files in `$SGE_ROOT/dbwriter/lib` except for the JDBC driver JAR file.

## Do the Binary Update

As user root extract the `gcs-<version>-arco.tar.gz` archive in the `$SGE_ROOT` directory.

```bash
cd $SGE_ROOT
tar xzf <path-to-packages>/gcs-<version>-arco.tar.gz
```

## Adjustments for the Update: Older than 9.1.2 to 9.1.2 (or newer)

### Update the Java Version
If you are updating from a version older than 9.1.2
to a version greater than or equal to 9.1.2, you need to adjust the Java version in the DBWriter startup script.

Older versions required Java version 1.8.0,
The current DBWriter version requires Java version 11 and can be used with current Java versions (tested up to Java 25).

Edit `$SGE_ROOT/$SGE_CELL/common/sgedbwriter`,  
search for `JAVA_HOME`,   
and set `JAVA_HOME` to the path of a Java version >= 11.

### Update the Reporting File Type

Older versions of DBWriter used the old reporting file format (colon-separated lines).  
Beginning with version 9.1.2, DBWriter uses the new one-line JSON format.  

If you had been running an older version, the global configuration, `reporting_params`, contained the setting
`old_reporting=true`. Change this setting to `false` or remove it.

```bash
qconf -mconf
# in the editor adjust the setting `old_reporting` to `false` or remove it
```

Change the path to the reporting file in the `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf` file:

Edit `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf`,  
search for `DBWRITER_REPORTING_FILE=`,   
to the file name append the suffix `.jsonl` to make it `reporting.jsonl`.

## Update the Database Schema

As user `root`, run the `updatedb.sh` script.
It will verify the database schema version and update it if necessary.

Example for an update of DBWriter to schema version 9.1.2:

```bash
source $SGE_ROOT/$SGE_CELL/common/settings.sh
cd $SGE_ROOT/dbwriter
./updatedb.sh

Installation / Upgrade for the @@ARCO_NAME@@ database
-----------------------------------------------------


Java setup
----------

ARCo needs at least java 11

Enter the path to your java installation [] >> /usr/lib/jvm/java-11-openjdk-amd64/

Enter your SGE_ROOT [/opt/gcs] >>

Enter your SGE_CELL [default] >>

Enter the path to the dbwriter configuration file [/opt/gcs/default/common/dbwriter.conf]>>

Database connection test
------------------------

Searching for the jdbc driver com.mysql.jdbc.Driver
in directory /opt/gcs/dbwriter/lib

OK, jdbc driver found

Should the connection to the database be tested? (y/n) [y] >>


Test database connection to 'jdbc:mysql://mysqldb.example.com:3306/arco' ... OK

Shall we only print all sql statements which will be executed during the upgrade? (y/n) [y] >> n

Query database version ... found version 10 6.2u1
New version of the database model is needed

Should the database model be upgraded to version 11 GCS-9.1.2? (y/n) [y] >> 

Upgrade to database model version 11 GCS-9.1.2... 

Version with name 6.2u1 is already installed. It will be skipped.
Install version GCS-9.1.2 (id=11) -------
Drop view view_ar_time_usage
Drop view view_job_times
Drop view view_job_times_subquery
Drop view view_accounting
Drop view view_ar_attribute
Drop view view_ar_log
Drop view view_ar_resource_usage
Drop view view_ar_usage
Drop view view_job_log
Drop view view_jobs_completed
Modify column ar_number in sge_ar to BIGINT
Modify columns j_job_number and j_task_number in sge_job to BIGINT
Recreate view view_accounting
Recreate view view_ar_attribute
Recreate view view_ar_log
Recreate view view_ar_resource_usage
Recreate view view_ar_usage
Recreate view view_job_log
Recreate view view_job_times_subquery
Recreate view view_job_times
Recreate view view_ar_time_usage
Recreate view view_jobs_completed
Update version table
committing changes
Version GCS-9.1.2 (id=11) successfully installed
OK
```

## Add JDBC URL Parameters

`updatedb.sh` keeps the database connection settings of `dbwriter.conf` and does not ask for
additional JDBC URL parameters. To add parameters with the update, e.g. for an encrypted
connection, append them to `DBWRITER_URL` in `$SGE_ROOT/$SGE_CELL/common/dbwriter.conf` before
restarting DBWriter, as described for an existing installation in the section
**Encrypt the Database Connection**. After the restart, check the DBWriter log file
`$SGE_ROOT/$SGE_CELL/spool/dbwriter/dbwriter.log` for the database connection.

Alternatively, run `inst_dbwriter` instead of `updatedb.sh`, as described in the section
**Interactive Installation**, and use the existing dbwriter configuration file. The installer asks
all questions with the current settings as defaults, so you can enter the parameters and keep the
other settings with `RETURN`. Like `updatedb.sh`, it updates the database schema if necessary. It
also creates the start script and the startup service again and starts DBWriter, so the section
**Restart DBWriter** is not needed.

## Restart DBWriter

You need to be user `root` to start DBWriter.

If DBWriter has been installed as a Systemd service, start DBWriter via Systemd:

```bash
systemctl start ocs<port>-dbwriter.service
```

otherwise use the `sgedbwriter` script:

```bash
$SGE_ROOT/$SGE_CELL/common/sgedbwriter start
```

[//]: # (Each file has to end with two empty lines)

