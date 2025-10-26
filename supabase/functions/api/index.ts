import { serve } from "https://deno.land/std@0.168.0/http/server.ts"
import { createClient } from 'https://cdn.jsdelivr.net/npm/@supabase/supabase-js/+esm'

const corsHeaders = {
  'Access-Control-Allow-Origin': '*',
  'Access-Control-Allow-Headers': 'authorization, x-client-info, apikey, content-type, x-requested-with, accept, accept-encoding, accept-language, cache-control, connection, host, pragma, referer, sec-fetch-dest, sec-fetch-mode, sec-fetch-site, sec-ch-ua, sec-ch-ua-mobile, sec-ch-ua-platform, x-endpoint',
  'Access-Control-Allow-Methods': 'GET, POST, PUT, DELETE, OPTIONS, PATCH',
  'Access-Control-Max-Age': '86400',
}

serve(async (req) => {
  // Handle CORS preflight requests
  if (req.method === 'OPTIONS') {
    return new Response('ok', { headers: corsHeaders })
  }

  try {
    // Initialize Supabase client with service role key to bypass RLS
    const supabaseClient = createClient(
      Deno.env.get('SUPABASE_URL') ?? '',
      Deno.env.get('SUPABASE_SERVICE_ROLE_KEY') ?? ''
    )

    const url = new URL(req.url)
    const pathname = url.pathname
    console.log(`Incoming request: ${req.method} ${pathname}`)
    
    // Extract path after /functions/v1/api
    const apiPrefix = '/functions/v1/api'
    let path = '/'
    if (pathname.startsWith(apiPrefix)) {
      const remaining = pathname.substring(apiPrefix.length)
      path = remaining || '/'
    }
    
    const endpoint = req.headers.get('X-Endpoint') || ''
    console.log(`X-Endpoint header: ${endpoint}`)

    // Route handling based on X-Endpoint header
    if (endpoint.includes('sensor-data')) {
      console.log('Routing to handleSensorData')
      return await handleSensorData(supabaseClient, req)
    } else if (endpoint.includes('motor-status')) {
      console.log('Routing to handleMotorStatus')
      return await handleMotorStatus(supabaseClient, req)
    } else if (endpoint.includes('heartbeat')) {
      console.log('Routing to handleHeartbeat')
      return await handleHeartbeat(supabaseClient, req)
    } else if (endpoint.includes('system-alert')) {
      console.log('Routing to handleSystemAlert')
      return await handleSystemAlert(supabaseClient, req)
    } else if (endpoint.includes('tanks')) {
      console.log('Routing to handleTanks')
      return await handleTanks(supabaseClient, req)
    } else if (endpoint.includes('motor-events')) {
      console.log('Routing to handleMotorEvents')
      return await handleMotorEvents(supabaseClient, req)
    } else if (endpoint.includes('alerts')) {
      console.log('Routing to handleAlerts')
      return await handleAlerts(supabaseClient, req)
    } else if (endpoint.includes('system-status')) {
      console.log('Routing to handleSystemStatus')
      return await handleSystemStatus(supabaseClient, req)
    } else if (endpoint.includes('consumption')) {
      if (endpoint.includes('daily')) {
        console.log('Routing to handleConsumption (daily)')
        return await handleConsumption(supabaseClient, req, 'daily')
      } else if (endpoint.includes('monthly')) {
        console.log('Routing to handleConsumption (monthly)')
        return await handleConsumption(supabaseClient, req, 'monthly')
      }
    } else if (endpoint.includes('esp32register')) {
      console.log('Routing to handleESP32Register')
      return await handleESP32Register(supabaseClient, req)
    } else {
      console.log('No route matched, returning default response')
      return new Response(JSON.stringify({ message: 'API is working', endpoints: ['sensor-data', 'motor-status', 'heartbeat', 'system-alert', 'tanks', 'motor-events', 'alerts', 'system-status', 'consumption/daily', 'consumption/monthly', 'esp32register'], endpoint: endpoint }), {
        headers: { ...corsHeaders, 'Content-Type': 'application/json' }
      })
    }
  } catch (error) {
    console.error('Error:', error)
    return new Response(JSON.stringify({ error: error.message }), {
      status: 500,
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }
})

// Handle tank data
async function handleTanks(supabaseClient, req) {
  if (req.method === 'GET') {
    const { data, error } = await supabaseClient
      .from('tank_readings')
      .select('*')
      .order('timestamp', { ascending: false })
      .limit(100)

    if (error) throw error

    // Group by tank type and get latest reading
    const tanks = {}
    data.forEach(reading => {
      if (!tanks[reading.tank_type]) {
        tanks[reading.tank_type] = reading
      }
    })

    return new Response(JSON.stringify(Object.values(tanks)), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle motor events
async function handleMotorEvents(supabaseClient, req) {
  if (req.method === 'GET') {
    const { data, error } = await supabaseClient
      .from('motor_events')
      .select('*')
      .order('timestamp', { ascending: false })
      .limit(50)

    if (error) throw error

    return new Response(JSON.stringify(data), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('motor_events')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify(data[0]), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle consumption data
async function handleConsumption(supabaseClient, req, period) {
  if (req.method === 'GET') {
    let query = supabaseClient
      .from('tank_readings')
      .select('timestamp, level_liters, tank_type')

    if (period === 'daily') {
      // Get last 24 hours
      const yesterday = new Date()
      yesterday.setDate(yesterday.getDate() - 1)
      query = query.gte('timestamp', yesterday.toISOString())
    } else if (period === 'monthly') {
      // Get last 30 days
      const lastMonth = new Date()
      lastMonth.setDate(lastMonth.getDate() - 30)
      query = query.gte('timestamp', lastMonth.toISOString())
    }

    const { data, error } = await query
      .order('timestamp', { ascending: true })

    if (error) throw error

    // Process data for consumption calculation
    const consumptionData: Array<{date: string, consumption: number, timestamp: string}> = []
    const dailyMap = new Map()

    data.forEach(reading => {
      const date = new Date(reading.timestamp).toDateString()
      if (!dailyMap.has(date)) {
        dailyMap.set(date, [])
      }
      dailyMap.get(date).push(reading)
    })

    dailyMap.forEach((readings, date) => {
      if (readings.length > 1) {
        const first = readings[0]
        const last = readings[readings.length - 1]
        const consumption = Math.max(0, first.level_liters - last.level_liters)
        consumptionData.push({
          date,
          consumption,
          timestamp: last.timestamp
        })
      }
    })

    return new Response(JSON.stringify(consumptionData), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle alerts
async function handleAlerts(supabaseClient, req) {
  if (req.method === 'GET') {
    const { data, error } = await supabaseClient
      .from('alerts')
      .select('*')
      .order('timestamp', { ascending: false })
      .limit(50)

    if (error) throw error

    return new Response(JSON.stringify(data), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('alerts')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify(data[0]), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Helper function to determine ESP32 status consistently
async function getESP32Status(supabaseClient) {
  let esp32_top_status = 'offline';
  let esp32_sump_status = 'offline';

  try {
    // Check recent device heartbeats within last 5 minutes
    const fiveMinutesAgo = new Date(Date.now() - 5 * 60 * 1000).toISOString();
    
    const { data: recentHeartbeats, error: heartbeatError } = await supabaseClient
      .from('device_heartbeats')
      .select('esp32_id, timestamp')
      .gte('timestamp', fiveMinutesAgo)
      .order('timestamp', { ascending: false });

    if (!heartbeatError && recentHeartbeats) {
      const topHeartbeat = recentHeartbeats.find(h => h.esp32_id === 'TOP_TANK');
      const sumpHeartbeat = recentHeartbeats.find(h => h.esp32_id === 'SUMP_TANK');
      
      if (topHeartbeat) esp32_top_status = 'online';
      if (sumpHeartbeat) esp32_sump_status = 'online';
    }

    // Fallback: Check device status table for devices seen within last 10 minutes
    if (esp32_top_status === 'offline' || esp32_sump_status === 'offline') {
      const tenMinutesAgo = new Date(Date.now() - 10 * 60 * 1000).toISOString();
      
      const { data: devices, error: deviceError } = await supabaseClient
        .from('esp32_devices')
        .select('id, device_type, status, last_seen')
        .gte('last_seen', tenMinutesAgo)
        .order('last_seen', { ascending: false });

      if (!deviceError && devices) {
        const topDevice = devices.find(d => d.device_type === 'top_tank');
        const sumpDevice = devices.find(d => d.device_type === 'sump_tank');
        
        if (esp32_top_status === 'offline' && topDevice) esp32_top_status = 'online';
        if (esp32_sump_status === 'offline' && sumpDevice) esp32_sump_status = 'online';
      }
    }
  } catch (error) {
    console.error('Error checking ESP32 status:', error);
    // Return offline status on error
  }

  return { esp32_top_status, esp32_sump_status };
}

// Handle system status
async function handleSystemStatus(supabaseClient, req) {
  if (req.method === 'GET') {
    // Get ESP32 status using consistent logic
    const { esp32_top_status, esp32_sump_status } = await getESP32Status(supabaseClient);
    
    // Get latest system status from database
    const { data, error } = await supabaseClient
      .from('system_status')
      .select('*')
      .order('timestamp', { ascending: false })
      .limit(1)

    if (error) throw error

    const baseStatus = data[0] || {
      wifi_connected: true,
      temperature: 25,
      uptime: '0d 0h 0m',
      battery_level: 100
    };

    // Override with real-time ESP32 status
    const status = {
      ...baseStatus,
      esp32_top_status,
      esp32_sump_status,
      wifi_connected: esp32_top_status === 'online' || esp32_sump_status === 'online',
      timestamp: new Date().toISOString()
    };

    return new Response(JSON.stringify(status), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('system_status')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify(data[0]), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle ESP32 sensor data
async function handleSensorData(supabaseClient, req) {
  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('tank_readings')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify({ success: true }), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle ESP32 motor status
async function handleMotorStatus(supabaseClient, req) {
  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('motor_events')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify({ success: true }), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle ESP32 heartbeat
async function handleHeartbeat(supabaseClient, req) {
  if (req.method === 'POST') {
    const body = await req.json()
    // Update device last seen
    const { error } = await supabaseClient
      .from('esp32_devices')
      .update({ last_seen: new Date().toISOString(), status: 'online' })
      .eq('id', body.esp32_id)

    if (error) throw error

    return new Response(JSON.stringify({ success: true }), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}

// Handle ESP32 device registration
async function handleESP32Register(supabaseClient, req) {
  console.log('handleESP32Register called')
  console.log('Request method:', req.method)
  console.log('Request headers:', Object.fromEntries(req.headers.entries()))
  
  if (req.method === 'POST') {
    console.log('Processing POST request')
    
    try {
      console.log('Attempting to parse request body...')
      const body = await req.json()
      console.log('Request body parsed successfully:', body)
      console.log('Body type:', typeof body)
      console.log('Body keys:', Object.keys(body))
    
    // Validate required fields
    const requiredFields = ['esp32_id', 'mac_address', 'device_type', 'ip_address', 'firmware_version']
    const missingFields = requiredFields.filter(field => !body[field])
    if (missingFields.length > 0) {
      console.error('Missing required fields:', missingFields)
      console.error('Received body keys:', Object.keys(body))
      console.error('Received body values:', body)
      return new Response(JSON.stringify({ 
        success: false, 
        error: 'Missing required fields', 
        missingFields: missingFields,
        receivedFields: Object.keys(body),
        requiredFields: requiredFields
      }), {
        status: 400,
        headers: { ...corsHeaders, 'Content-Type': 'application/json' }
      })
    }
    
    // Generate unique API key and HMAC secret
    const apiKey = `api_${Date.now()}_${Math.random().toString(36).substring(2, 15)}`
    const hmacSecret = `hmac_${Date.now()}_${Math.random().toString(36).substring(2, 15)}`
    console.log('Generated keys:', { apiKey: apiKey.substring(0, 20) + '...', hmacSecret: hmacSecret.substring(0, 20) + '...' })
    
    // Insert into devices table for authentication (use upsert to handle existing devices)
    const deviceInsertData = {
      device_id: body.esp32_id,
      device_name: `${body.device_type} Controller`,
      device_type: 'esp32',
      api_key: apiKey,
      hmac_secret: hmacSecret,
      is_active: true
    }
    console.log('Upserting into devices table:', deviceInsertData)
    
    const { data: deviceData, error: deviceError } = await supabaseClient
      .from('devices')
      .upsert([deviceInsertData], { onConflict: 'device_id' })
      .select()
      .single()

    if (deviceError) {
      console.error('Error upserting device:', deviceError)
      return new Response(JSON.stringify({ success: false, error: 'Failed to register device authentication', details: deviceError }), {
        status: 500,
        headers: { ...corsHeaders, 'Content-Type': 'application/json' }
      })
    }
    console.log('Device upserted successfully:', deviceData)

    // Insert into esp32_devices table for device info
    const esp32InsertData = {
      id: body.esp32_id,
      mac_address: body.mac_address,
      ip_address: body.ip_address, // Will be cast to INET by PostgreSQL
      device_type: body.device_type,
      firmware_version: body.firmware_version,
      status: 'online',
      last_seen: new Date().toISOString(),
      registered_at: new Date().toISOString()
    }
    console.log('Upserting into esp32_devices table:', esp32InsertData)
    
    const { data: esp32Data, error: esp32Error } = await supabaseClient
      .from('esp32_devices')
      .upsert([esp32InsertData], { onConflict: 'id' })
      .select()
      .single()

    if (esp32Error) {
      console.error('Error upserting ESP32 device:', esp32Error)
      return new Response(JSON.stringify({ success: false, error: 'Failed to register ESP32 device', details: esp32Error }), {
        status: 500,
        headers: { ...corsHeaders, 'Content-Type': 'application/json' }
      })
    }
    console.log('ESP32 device upserted successfully:', esp32Data)

    return new Response(JSON.stringify({ 
      success: true, 
      api_key: apiKey, 
      hmac_secret: hmacSecret,
      device_id: body.esp32_id
    }), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
    } catch (parseError) {
      console.error('Error parsing request body:', parseError)
      return new Response(JSON.stringify({ 
        success: false, 
        error: 'Invalid JSON in request body', 
        details: parseError instanceof Error ? parseError.message : 'Unknown parsing error',
        receivedContentType: req.headers.get('content-type'),
        receivedBody: await req.text() // Log the raw body
      }), {
        status: 400,
        headers: { ...corsHeaders, 'Content-Type': 'application/json' }
      })
    }
  } else {
    return new Response(JSON.stringify({ error: 'Method not allowed' }), {
      status: 405,
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }
}

// Handle ESP32 system alert
async function handleSystemAlert(supabaseClient, req) {
  if (req.method === 'POST') {
    const body = await req.json()
    const { data, error } = await supabaseClient
      .from('alerts')
      .insert([body])
      .select()

    if (error) throw error

    return new Response(JSON.stringify({ success: true }), {
      headers: { ...corsHeaders, 'Content-Type': 'application/json' }
    })
  }

  return new Response(JSON.stringify({ error: 'Method not allowed' }), {
    status: 405,
    headers: { ...corsHeaders, 'Content-Type': 'application/json' }
  })
}
