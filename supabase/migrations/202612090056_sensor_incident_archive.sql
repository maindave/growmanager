-- Persistent, project-scoped diagnostic snapshots and deduplicated incidents.
create table public.sensor_diagnostic_reports (
 workspace_id uuid not null references public.workspaces(id) on delete cascade,
 device_key text not null check(length(device_key) between 1 and 80),
 observed_at timestamptz not null,
 received_at timestamptz not null default now(),
 payload jsonb not null check(jsonb_typeof(payload)='object' and octet_length(payload::text)<=32768),
 primary key(workspace_id,device_key)
);
create table public.sensor_incident_archive (
 workspace_id uuid not null references public.workspaces(id) on delete cascade,
 device_key text not null check(length(device_key) between 1 and 80),
 boot_id bigint not null check(boot_id between 1 and 4294967295),
 incident_id bigint not null check(incident_id between 1 and 4294967295),
 firmware text not null,
 report_uptime_ms bigint not null,
 report_epoch bigint not null,
 first_received_at timestamptz not null default now(),
 last_received_at timestamptz not null default now(),
 record jsonb not null check(jsonb_typeof(record)='object'),
 primary key(workspace_id,device_key,boot_id,incident_id)
);
create index sensor_incident_archive_recent on public.sensor_incident_archive(workspace_id,device_key,last_received_at desc);
alter table public.sensor_diagnostic_reports enable row level security;
alter table public.sensor_diagnostic_reports force row level security;
alter table public.sensor_incident_archive enable row level security;
alter table public.sensor_incident_archive force row level security;
revoke all on public.sensor_diagnostic_reports,public.sensor_incident_archive from anon,authenticated;
grant select on public.sensor_diagnostic_reports,public.sensor_incident_archive to authenticated;
create policy sensor_reports_member on public.sensor_diagnostic_reports for select to authenticated using(public.is_workspace_member(workspace_id));
create policy sensor_incidents_member on public.sensor_incident_archive for select to authenticated using(public.is_workspace_member(workspace_id));

-- Internal writer: never exposed directly to client or device roles.
create function public.store_sensor_diagnostic_report(p_workspace_id uuid,p_device_key text,p_report jsonb,p_observed_at timestamptz)
returns void language plpgsql security definer set search_path=public,extensions as $$
declare item jsonb; boot bigint; uptime bigint; epoch bigint;
begin
 if p_device_key is null or length(trim(p_device_key)) not between 1 and 80 then raise exception 'invalid_device_key'; end if;
 if p_observed_at is null or p_observed_at>now()+interval '2 minutes' or p_observed_at<now()-interval '7 days' then raise exception 'invalid_sample_time'; end if;
 if p_report is null or jsonb_typeof(p_report) is distinct from 'object' or octet_length(p_report::text)>32768
 or p_report->>'schemaVersion' is distinct from '1' or jsonb_typeof(p_report->'incidents') is distinct from 'array'
 or jsonb_array_length(p_report->'incidents')>6 or coalesce(p_report->>'bootId','')!~'^[0-9]{1,10}$'
 or coalesce(p_report->>'uptimeMs','')!~'^[0-9]{1,10}$' or length(coalesce(p_report->>'firmware','')) not between 1 and 80 then raise exception 'invalid_sensor_report'; end if;
 boot=(p_report->>'bootId')::bigint;uptime=(p_report->>'uptimeMs')::bigint;epoch=coalesce((p_report->>'epoch')::bigint,0);
 if boot not between 1 and 4294967295 or uptime not between 0 and 4294967295 or epoch not between 0 and 4294967295 then raise exception 'invalid_sensor_report'; end if;
 for item in select value from jsonb_array_elements(p_report->'incidents') loop
  if jsonb_typeof(item) is distinct from 'object' or coalesce(item->>'id','')!~'^[0-9]{1,10}$'
   or (item->>'id')::bigint not between 1 and 4294967295 or coalesce(item->>'sensor','') not in('1','2')
   or coalesce(item->>'failures','')!~'^[0-9]{1,10}$' or (item->>'failures')::bigint>4294967295
   or jsonb_typeof(item->'recovered') is distinct from 'boolean' or jsonb_typeof(item->'before') is distinct from 'array'
   or jsonb_array_length(item->'before')>8 then raise exception 'invalid_sensor_incident'; end if;
  insert into public.sensor_incident_archive(workspace_id,device_key,boot_id,incident_id,firmware,report_uptime_ms,report_epoch,record)
  values(p_workspace_id,p_device_key,boot,(item->>'id')::bigint,p_report->>'firmware',uptime,epoch,item)
  on conflict(workspace_id,device_key,boot_id,incident_id) do update set
   last_received_at=now(),record=excluded.record,report_uptime_ms=excluded.report_uptime_ms,report_epoch=excluded.report_epoch
  where (excluded.record->>'failures')::bigint>=(sensor_incident_archive.record->>'failures')::bigint
   and (sensor_incident_archive.record->>'recovered'='false' or excluded.record->>'recovered'='true');
 end loop;
 insert into public.sensor_diagnostic_reports(workspace_id,device_key,observed_at,payload)
 values(p_workspace_id,p_device_key,p_observed_at,p_report)
 on conflict(workspace_id,device_key) do update set observed_at=excluded.observed_at,received_at=now(),payload=excluded.payload
 where excluded.observed_at>=sensor_diagnostic_reports.observed_at;
end $$;
revoke all on function public.store_sensor_diagnostic_report(uuid,text,jsonb,timestamptz) from public,anon,authenticated;

create function public.save_sensor_diagnostic_report(p_workspace_id uuid,p_device_key text,p_report jsonb,p_observed_at timestamptz default now())
returns void language plpgsql security definer set search_path=public,extensions as $$
begin
 if not public.can_edit_workspace(p_workspace_id) then raise exception 'workspace_write_forbidden' using errcode='42501'; end if;
 perform public.store_sensor_diagnostic_report(p_workspace_id,p_device_key,p_report,p_observed_at);
end $$;
revoke all on function public.save_sensor_diagnostic_report(uuid,text,jsonb,timestamptz) from public,anon;
grant execute on function public.save_sensor_diagnostic_report(uuid,text,jsonb,timestamptz) to authenticated;

-- Device credentials are independent from environmental room ownership.
create table public.sensor_diagnostic_devices (
 workspace_id uuid not null references public.workspaces(id) on delete cascade,
 device_key text not null check(length(device_key) between 1 and 80),
 token_hash text not null,
 updated_at timestamptz not null default now(),
 primary key(workspace_id,device_key)
);
alter table public.sensor_diagnostic_devices enable row level security;
alter table public.sensor_diagnostic_devices force row level security;
revoke all on public.sensor_diagnostic_devices from public,anon,authenticated;
create function public.provision_sensor_diagnostics(p_workspace_id uuid,p_device_key text)
returns text language plpgsql security definer set search_path=public,extensions as $$
declare token text;
begin
 if not public.can_edit_workspace(p_workspace_id) then raise exception 'workspace_write_forbidden' using errcode='42501'; end if;
 if p_device_key is null or length(trim(p_device_key)) not between 1 and 80 then raise exception 'invalid_device_key'; end if;
 token=encode(gen_random_bytes(32),'hex');
 insert into public.sensor_diagnostic_devices(workspace_id,device_key,token_hash)
 values(p_workspace_id,p_device_key,encode(digest(token,'sha256'),'hex'))
 on conflict(workspace_id,device_key) do update set token_hash=excluded.token_hash,updated_at=now();
 return token;
end $$;
revoke all on function public.provision_sensor_diagnostics(uuid,text) from public,anon;
grant execute on function public.provision_sensor_diagnostics(uuid,text) to authenticated;

create function public.ingest_sensor_diagnostic_report(p_workspace_id uuid,p_device_key text,p_token text,p_report jsonb)
returns void language plpgsql security definer set search_path=public,extensions as $$
declare saved_hash text; observed_epoch bigint;
begin
 select token_hash into saved_hash from public.sensor_diagnostic_devices where workspace_id=p_workspace_id and device_key=p_device_key;
 if saved_hash is null or p_token is null or length(p_token)<>64 or saved_hash is distinct from encode(digest(p_token,'sha256'),'hex')
 then raise exception 'invalid_diagnostic_token' using errcode='42501'; end if;
 if coalesce(p_report->>'epoch','')!~'^[0-9]{1,10}$' then raise exception 'invalid_sample_time';end if;
 observed_epoch=(p_report->>'epoch')::bigint;
 perform public.store_sensor_diagnostic_report(p_workspace_id,p_device_key,p_report,to_timestamp(observed_epoch));
end $$;
revoke all on function public.ingest_sensor_diagnostic_report(uuid,text,text,jsonb) from public;
grant execute on function public.ingest_sensor_diagnostic_report(uuid,text,text,jsonb) to anon,authenticated;
